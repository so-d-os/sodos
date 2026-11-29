D:
cd \SOURCE\SODOS\src13
..\develop\kbuild\NASM.EXE -f bin -o kernel\ap_tramp.bin kernel\ap_tramp.asm
..\develop\kbuild\NASM.EXE -f elf64 kernel\kernel_entry.asm -o ..\develop\kbuild\OUT\kernel_kernel_entry.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\bootinfo.c -o ..\develop\kbuild\OUT\kernel_bootinfo.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\kernel.c -o ..\develop\kbuild\OUT\kernel_kernel.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c fs\files.c -o ..\develop\kbuild\OUT\fs_files.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c executables.c -o ..\develop\kbuild\OUT\executables.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c fs\fat.c -o ..\develop\kbuild\OUT\fs_fat.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c fs\partition.c -o ..\develop\kbuild\OUT\fs_partition.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c fs\fat_format.c -o ..\develop\kbuild\OUT\fs_fat_format.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c video\visual.c -o ..\develop\kbuild\OUT\video_visual.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c video\font8x8_data.c -o ..\develop\kbuild\OUT\video_font8x8_data.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c video\font8x16_data.c -o ..\develop\kbuild\OUT\video_font8x16_data.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c video\fbcon.c -o ..\develop\kbuild\OUT\video_fbcon.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c video\gpu.c -o ..\develop\kbuild\OUT\video_gpu.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c video\wfont.c -o ..\develop\kbuild\OUT\video_wfont.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c video\prtscr.c -o ..\develop\kbuild\OUT\video_prtscr.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\serial.c -o ..\develop\kbuild\OUT\kernel_serial.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\idt.c -o ..\develop\kbuild\OUT\kernel_idt.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\isr.c -o ..\develop\kbuild\OUT\kernel_isr.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\pic.c -o ..\develop\kbuild\OUT\kernel_pic.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\irq.c -o ..\develop\kbuild\OUT\kernel_irq.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\ps2in.c -o ..\develop\kbuild\OUT\kernel_ps2in.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\smp.c -o ..\develop\kbuild\OUT\kernel_smp.o
..\develop\kbuild\NASM.EXE -f elf64 kernel\ap_blob.asm -o ..\develop\kbuild\OUT\kernel_ap_blob.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\reboot.c -o ..\develop\kbuild\OUT\kernel_reboot.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\xhci.c -o ..\develop\kbuild\OUT\kernel_xhci.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\i2chid.c -o ..\develop\kbuild\OUT\kernel_i2chid.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\nvme.c -o ..\develop\kbuild\OUT\kernel_nvme.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\interrupt_stack.c -o ..\develop\kbuild\OUT\kernel_interrupt_stack.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\trace.c -o ..\develop\kbuild\OUT\kernel_trace.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c fs\drives.c -o ..\develop\kbuild\OUT\fs_drives.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c fs\fsdrv.c -o ..\develop\kbuild\OUT\fs_fsdrv.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\env.c -o ..\develop\kbuild\OUT\kernel_env.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\linkext.c -o ..\develop\kbuild\OUT\kernel_linkext.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\wine.c -o ..\develop\kbuild\OUT\kernel_wine.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\vmem.c -o ..\develop\kbuild\OUT\kernel_vmem.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\bootpak.c -o ..\develop\kbuild\OUT\kernel_bootpak.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\mm.c -o ..\develop\kbuild\OUT\kernel_mm.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c net\net.c -o ..\develop\kbuild\OUT\net_net.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c net\httpd.c -o ..\develop\kbuild\OUT\net_httpd.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c net\png.c -o ..\develop\kbuild\OUT\net_png.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c net\wpa.c -o ..\develop\kbuild\OUT\net_wpa.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c net\rtw89.c -o ..\develop\kbuild\OUT\net_rtw89.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c net\wifi.c -o ..\develop\kbuild\OUT\net_wifi.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c net\r8125.c -o ..\develop\kbuild\OUT\net_r8125.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c net\virtio_net.c -o ..\develop\kbuild\OUT\net_virtio_net.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\module.c -o ..\develop\kbuild\OUT\kernel_module.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\elf.c -o ..\develop\kbuild\OUT\kernel_elf.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\sched.c -o ..\develop\kbuild\OUT\kernel_sched.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\kthread.c -o ..\develop\kbuild\OUT\kernel_kthread.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\kexports.c -o ..\develop\kbuild\OUT\kernel_kexports.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\keymap.c -o ..\develop\kbuild\OUT\kernel_keymap.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\clip.c -o ..\develop\kbuild\OUT\kernel_clip.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\vt.c -o ..\develop\kbuild\OUT\kernel_vt.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\version.c -o ..\develop\kbuild\OUT\kernel_version.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\thermal.c -o ..\develop\kbuild\OUT\kernel_thermal.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\hang.c -o ..\develop\kbuild\OUT\kernel_hang.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\troca.c -o ..\develop\kbuild\OUT\kernel_troca.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\audio.c -o ..\develop\kbuild\OUT\kernel_audio.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_help.c -o ..\develop\kbuild\OUT\shell_cmd_help.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_keyb.c -o ..\develop\kbuild\OUT\shell_cmd_keyb.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_more.c -o ..\develop\kbuild\OUT\shell_cmd_more.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_echo.c -o ..\develop\kbuild\OUT\shell_cmd_echo.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_ls.c -o ..\develop\kbuild\OUT\shell_cmd_ls.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_clear.c -o ..\develop\kbuild\OUT\shell_cmd_clear.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_cls.c -o ..\develop\kbuild\OUT\shell_cmd_cls.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_history.c -o ..\develop\kbuild\OUT\shell_cmd_history.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_type.c -o ..\develop\kbuild\OUT\shell_cmd_type.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_find.c -o ..\develop\kbuild\OUT\shell_cmd_find.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_tail.c -o ..\develop\kbuild\OUT\shell_cmd_tail.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_pause.c -o ..\develop\kbuild\OUT\shell_cmd_pause.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_load.c -o ..\develop\kbuild\OUT\shell_cmd_load.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_edit.c -o ..\develop\kbuild\OUT\shell_cmd_edit.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_asm.c -o ..\develop\kbuild\OUT\shell_cmd_asm.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_free.c -o ..\develop\kbuild\OUT\shell_cmd_free.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_smp.c -o ..\develop\kbuild\OUT\shell_cmd_smp.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_visual.c -o ..\develop\kbuild\OUT\shell_cmd_visual.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_mouse.c -o ..\develop\kbuild\OUT\shell_cmd_mouse.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_usb.c -o ..\develop\kbuild\OUT\shell_cmd_usb.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_audio.c -o ..\develop\kbuild\OUT\shell_cmd_audio.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_win.c -o ..\develop\kbuild\OUT\shell_cmd_win.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_ping.c -o ..\develop\kbuild\OUT\shell_cmd_ping.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_dlls.c -o ..\develop\kbuild\OUT\shell_cmd_dlls.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_net.c -o ..\develop\kbuild\OUT\shell_cmd_net.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_api.c -o ..\develop\kbuild\OUT\shell_cmd_api.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_kill.c -o ..\develop\kbuild\OUT\shell_cmd_kill.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_limpa.c -o ..\develop\kbuild\OUT\shell_cmd_limpa.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c shell\cmd_ctrl.c -o ..\develop\kbuild\OUT\shell_cmd_ctrl.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_mount.c -o ..\develop\kbuild\OUT\disks_cmd_mount.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_dir.c -o ..\develop\kbuild\OUT\disks_cmd_dir.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_cat.c -o ..\develop\kbuild\OUT\disks_cmd_cat.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_fdisk.c -o ..\develop\kbuild\OUT\disks_cmd_fdisk.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_format.c -o ..\develop\kbuild\OUT\disks_cmd_format.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_copy.c -o ..\develop\kbuild\OUT\disks_cmd_copy.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_move.c -o ..\develop\kbuild\OUT\disks_cmd_move.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_disks.c -o ..\develop\kbuild\OUT\disks_cmd_disks.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_df.c -o ..\develop\kbuild\OUT\disks_cmd_df.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c disks\cmd_dstat.c -o ..\develop\kbuild\OUT\disks_cmd_dstat.o
..\develop\kbuild\NASM.EXE -f elf64 shell\cmd_shutdown.asm -o ..\develop\kbuild\OUT\shell_cmd_shutdown.o
..\develop\kbuild\NASM.EXE -f elf64 kernel\isr_stubs.asm -o ..\develop\kbuild\OUT\kernel_isr_stubs.o
..\develop\kbuild\NASM.EXE -f elf64 kernel\irq_stubs.asm -o ..\develop\kbuild\OUT\kernel_irq_stubs.o
..\develop\kbuild\NASM.EXE -f elf64 kernel\modrun.asm -o ..\develop\kbuild\OUT\kernel_modrun.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\mstk.c -o ..\develop\kbuild\OUT\kernel_mstk.o
..\develop\kbuild\NASM.EXE -f elf64 kernel\multiboot_header.asm -o ..\develop\kbuild\OUT\kernel_multiboot_header.o
..\develop\kbuild\CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler\include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler -c kernel\efistub.c -o ..\develop\kbuild\OUT\kernel_efistub.o
..\develop\kbuild\KLD.EXE @..\develop\kbuild\KLD1.TXT
..\develop\kbuild\KLD.EXE @..\develop\kbuild\KLD2.TXT
