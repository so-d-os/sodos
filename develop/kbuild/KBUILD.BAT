D:
cd \SOURCE\SODOS\src13
echo KBUILD: kernel do SODOS compilado no SODOS (106 etapas; o visual.c leva uns 3 min)
..\develop\kbuild\BUILDNUM.EXE
..\develop\kbuild\NASM.EXE -f bin -o kernel\ap_tramp.bin kernel\ap_tramp.asm
echo [1/106] kernel/kernel_entry.asm
..\develop\kbuild\NASM.EXE -f elf64 kernel/kernel_entry.asm -o ..\develop\kbuild\OUT\kernel_kernel_entry.o
echo [2/106] kernel/bootinfo.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\bootinfo.c -o ..\develop\kbuild\OUT\kernel_bootinfo.o
echo [3/106] kernel/kernel.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\kernel.c -o ..\develop\kbuild\OUT\kernel_kernel.o
echo [4/106] fs/files.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c fs\files.c -o ..\develop\kbuild\OUT\fs_files.o
echo [5/106] executables.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c executables.c -o ..\develop\kbuild\OUT\executables.o
echo [6/106] fs/fat.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c fs\fat.c -o ..\develop\kbuild\OUT\fs_fat.o
echo [7/106] fs/partition.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c fs\partition.c -o ..\develop\kbuild\OUT\fs_partition.o
echo [8/106] fs/fat_format.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c fs\fat_format.c -o ..\develop\kbuild\OUT\fs_fat_format.o
echo [9/106] video/visual.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c video\visual.c -o ..\develop\kbuild\OUT\video_visual.o
echo [10/106] video/font8x8_data.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c video\font8x8_data.c -o ..\develop\kbuild\OUT\video_font8x8_data.o
echo [11/106] video/font8x16_data.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c video\font8x16_data.c -o ..\develop\kbuild\OUT\video_font8x16_data.o
echo [12/106] video/fbcon.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c video\fbcon.c -o ..\develop\kbuild\OUT\video_fbcon.o
echo [13/106] video/gpu.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c video\gpu.c -o ..\develop\kbuild\OUT\video_gpu.o
echo [14/106] video/wfont.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -DWFONT_CP850 -c video\wfont.c -o ..\develop\kbuild\OUT\video_wfont.o
echo [15/106] video/prtscr.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c video\prtscr.c -o ..\develop\kbuild\OUT\video_prtscr.o
echo [16/106] kernel/serial.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\serial.c -o ..\develop\kbuild\OUT\kernel_serial.o
echo [17/106] kernel/idt.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\idt.c -o ..\develop\kbuild\OUT\kernel_idt.o
echo [18/106] kernel/isr.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\isr.c -o ..\develop\kbuild\OUT\kernel_isr.o
echo [19/106] kernel/pic.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\pic.c -o ..\develop\kbuild\OUT\kernel_pic.o
echo [20/106] kernel/irq.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\irq.c -o ..\develop\kbuild\OUT\kernel_irq.o
echo [21/106] kernel/ps2in.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\ps2in.c -o ..\develop\kbuild\OUT\kernel_ps2in.o
echo [22/106] kernel/smp.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\smp.c -o ..\develop\kbuild\OUT\kernel_smp.o
echo [23/106] kernel/ap_blob.asm
..\develop\kbuild\NASM.EXE -f elf64 kernel/ap_blob.asm -o ..\develop\kbuild\OUT\kernel_ap_blob.o
echo [24/106] kernel/reboot.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\reboot.c -o ..\develop\kbuild\OUT\kernel_reboot.o
echo [25/106] kernel/xhci.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\xhci.c -o ..\develop\kbuild\OUT\kernel_xhci.o
echo [26/106] kernel/i2chid.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\i2chid.c -o ..\develop\kbuild\OUT\kernel_i2chid.o
echo [27/106] kernel/nvme.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\nvme.c -o ..\develop\kbuild\OUT\kernel_nvme.o
echo [28/106] kernel/interrupt_stack.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\interrupt_stack.c -o ..\develop\kbuild\OUT\kernel_interrupt_stack.o
echo [29/106] kernel/trace.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\trace.c -o ..\develop\kbuild\OUT\kernel_trace.o
echo [30/106] fs/drives.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c fs\drives.c -o ..\develop\kbuild\OUT\fs_drives.o
echo [31/106] fs/fsdrv.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c fs\fsdrv.c -o ..\develop\kbuild\OUT\fs_fsdrv.o
echo [32/106] kernel/env.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\env.c -o ..\develop\kbuild\OUT\kernel_env.o
echo [33/106] kernel/linkext.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\linkext.c -o ..\develop\kbuild\OUT\kernel_linkext.o
echo [34/106] kernel/wine.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\wine.c -o ..\develop\kbuild\OUT\kernel_wine.o
echo [35/106] kernel/vmem.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\vmem.c -o ..\develop\kbuild\OUT\kernel_vmem.o
echo [36/106] kernel/bootpak.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\bootpak.c -o ..\develop\kbuild\OUT\kernel_bootpak.o
echo [37/106] kernel/mm.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\mm.c -o ..\develop\kbuild\OUT\kernel_mm.o
echo [38/106] net/net.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c net\net.c -o ..\develop\kbuild\OUT\net_net.o
echo [39/106] net/httpd.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c net\httpd.c -o ..\develop\kbuild\OUT\net_httpd.o
echo [40/106] net/png.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c net\png.c -o ..\develop\kbuild\OUT\net_png.o
echo [41/106] net/wpa.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c net\wpa.c -o ..\develop\kbuild\OUT\net_wpa.o
echo [42/106] net/rtw89.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c net\rtw89.c -o ..\develop\kbuild\OUT\net_rtw89.o
echo [43/106] net/wifi.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c net\wifi.c -o ..\develop\kbuild\OUT\net_wifi.o
echo [44/106] net/r8125.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c net\r8125.c -o ..\develop\kbuild\OUT\net_r8125.o
echo [45/106] net/virtio_net.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c net\virtio_net.c -o ..\develop\kbuild\OUT\net_virtio_net.o
echo [46/106] kernel/module.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\module.c -o ..\develop\kbuild\OUT\kernel_module.o
echo [47/106] kernel/elf.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\elf.c -o ..\develop\kbuild\OUT\kernel_elf.o
echo [48/106] kernel/sched.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\sched.c -o ..\develop\kbuild\OUT\kernel_sched.o
echo [49/106] kernel/kthread.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\kthread.c -o ..\develop\kbuild\OUT\kernel_kthread.o
echo [50/106] kernel/kexports.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\kexports.c -o ..\develop\kbuild\OUT\kernel_kexports.o
echo [51/106] kernel/keymap.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\keymap.c -o ..\develop\kbuild\OUT\kernel_keymap.o
echo [52/106] kernel/clip.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\clip.c -o ..\develop\kbuild\OUT\kernel_clip.o
echo [53/106] kernel/vt.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\vt.c -o ..\develop\kbuild\OUT\kernel_vt.o
echo [54/106] kernel/version.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\version.c -o ..\develop\kbuild\OUT\kernel_version.o
echo [55/106] kernel/thermal.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\thermal.c -o ..\develop\kbuild\OUT\kernel_thermal.o
echo [56/106] kernel/hang.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\hang.c -o ..\develop\kbuild\OUT\kernel_hang.o
echo [57/106] kernel/troca.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\troca.c -o ..\develop\kbuild\OUT\kernel_troca.o
echo [58/106] kernel/audio.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\audio.c -o ..\develop\kbuild\OUT\kernel_audio.o
echo [59/106] shell/cmd_help.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_help.c -o ..\develop\kbuild\OUT\shell_cmd_help.o
echo [60/106] shell/cmd_keyb.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_keyb.c -o ..\develop\kbuild\OUT\shell_cmd_keyb.o
echo [61/106] shell/cmd_more.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_more.c -o ..\develop\kbuild\OUT\shell_cmd_more.o
echo [62/106] shell/cmd_echo.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_echo.c -o ..\develop\kbuild\OUT\shell_cmd_echo.o
echo [63/106] shell/cmd_ls.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_ls.c -o ..\develop\kbuild\OUT\shell_cmd_ls.o
echo [64/106] shell/cmd_clear.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_clear.c -o ..\develop\kbuild\OUT\shell_cmd_clear.o
echo [65/106] shell/cmd_cls.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_cls.c -o ..\develop\kbuild\OUT\shell_cmd_cls.o
echo [66/106] shell/cmd_history.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_history.c -o ..\develop\kbuild\OUT\shell_cmd_history.o
echo [67/106] shell/cmd_type.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_type.c -o ..\develop\kbuild\OUT\shell_cmd_type.o
echo [68/106] shell/cmd_find.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_find.c -o ..\develop\kbuild\OUT\shell_cmd_find.o
echo [69/106] shell/cmd_tail.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_tail.c -o ..\develop\kbuild\OUT\shell_cmd_tail.o
echo [70/106] shell/cmd_pause.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_pause.c -o ..\develop\kbuild\OUT\shell_cmd_pause.o
echo [71/106] shell/cmd_load.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_load.c -o ..\develop\kbuild\OUT\shell_cmd_load.o
echo [72/106] shell/cmd_edit.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_edit.c -o ..\develop\kbuild\OUT\shell_cmd_edit.o
echo [73/106] shell/cmd_asm.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_asm.c -o ..\develop\kbuild\OUT\shell_cmd_asm.o
echo [74/106] shell/cmd_free.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_free.c -o ..\develop\kbuild\OUT\shell_cmd_free.o
echo [75/106] shell/cmd_smp.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_smp.c -o ..\develop\kbuild\OUT\shell_cmd_smp.o
echo [76/106] shell/cmd_visual.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_visual.c -o ..\develop\kbuild\OUT\shell_cmd_visual.o
echo [77/106] shell/cmd_mouse.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_mouse.c -o ..\develop\kbuild\OUT\shell_cmd_mouse.o
echo [78/106] shell/cmd_usb.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_usb.c -o ..\develop\kbuild\OUT\shell_cmd_usb.o
echo [79/106] shell/cmd_audio.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_audio.c -o ..\develop\kbuild\OUT\shell_cmd_audio.o
echo [80/106] shell/cmd_win.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_win.c -o ..\develop\kbuild\OUT\shell_cmd_win.o
echo [81/106] shell/cmd_ping.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_ping.c -o ..\develop\kbuild\OUT\shell_cmd_ping.o
echo [82/106] shell/cmd_dlls.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_dlls.c -o ..\develop\kbuild\OUT\shell_cmd_dlls.o
echo [83/106] shell/cmd_net.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_net.c -o ..\develop\kbuild\OUT\shell_cmd_net.o
echo [84/106] shell/cmd_api.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_api.c -o ..\develop\kbuild\OUT\shell_cmd_api.o
echo [85/106] shell/cmd_kill.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_kill.c -o ..\develop\kbuild\OUT\shell_cmd_kill.o
echo [86/106] shell/cmd_limpa.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_limpa.c -o ..\develop\kbuild\OUT\shell_cmd_limpa.o
echo [87/106] shell/cmd_ctrl.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_ctrl.c -o ..\develop\kbuild\OUT\shell_cmd_ctrl.o
echo [88/106] disks/cmd_mount.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_mount.c -o ..\develop\kbuild\OUT\disks_cmd_mount.o
echo [89/106] disks/cmd_dir.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_dir.c -o ..\develop\kbuild\OUT\disks_cmd_dir.o
echo [90/106] disks/cmd_cat.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_cat.c -o ..\develop\kbuild\OUT\disks_cmd_cat.o
echo [91/106] disks/cmd_fdisk.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_fdisk.c -o ..\develop\kbuild\OUT\disks_cmd_fdisk.o
echo [92/106] disks/cmd_format.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_format.c -o ..\develop\kbuild\OUT\disks_cmd_format.o
echo [93/106] disks/cmd_copy.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_copy.c -o ..\develop\kbuild\OUT\disks_cmd_copy.o
echo [94/106] disks/cmd_move.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_move.c -o ..\develop\kbuild\OUT\disks_cmd_move.o
echo [95/106] disks/cmd_disks.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_disks.c -o ..\develop\kbuild\OUT\disks_cmd_disks.o
echo [96/106] disks/cmd_df.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_df.c -o ..\develop\kbuild\OUT\disks_cmd_df.o
echo [97/106] disks/cmd_dstat.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_dstat.c -o ..\develop\kbuild\OUT\disks_cmd_dstat.o
echo [98/106] shell/cmd_shutdown.asm
..\develop\kbuild\NASM.EXE -f elf64 shell/cmd_shutdown.asm -o ..\develop\kbuild\OUT\shell_cmd_shutdown.o
echo [99/106] kernel/isr_stubs.asm
..\develop\kbuild\NASM.EXE -f elf64 kernel/isr_stubs.asm -o ..\develop\kbuild\OUT\kernel_isr_stubs.o
echo [100/106] kernel/irq_stubs.asm
..\develop\kbuild\NASM.EXE -f elf64 kernel/irq_stubs.asm -o ..\develop\kbuild\OUT\kernel_irq_stubs.o
echo [101/106] kernel/modrun.asm
..\develop\kbuild\NASM.EXE -f elf64 kernel/modrun.asm -o ..\develop\kbuild\OUT\kernel_modrun.o
echo [102/106] kernel/mstk.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\mstk.c -o ..\develop\kbuild\OUT\kernel_mstk.o
echo [103/106] kernel/multiboot_header.asm
..\develop\kbuild\NASM.EXE -f elf64 kernel/multiboot_header.asm -o ..\develop\kbuild\OUT\kernel_multiboot_header.o
echo [104/106] kernel/efistub.c
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\efistub.c -o ..\develop\kbuild\OUT\kernel_efistub.o
echo [105/106] KLD: kernel.elf e kernel.bin
..\develop\kbuild\KLD.EXE @..\develop\kbuild\KLD1.TXT
echo [106/106] KLD: kernel multiboot (OUT\KERNELMB.ELF)
..\develop\kbuild\KLD.EXE @..\develop\kbuild\KLD2.TXT
echo KBUILD: pronto
