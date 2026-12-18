/*
 * visual.c - Modo grafico
 * QEMU (-vga std, 16 MB) e v86 (WebAssembly, 16 MB) falam Bochs VBE.
 * Tenta 1920x1080, depois modos menores, em 32 bpp.
 * UEFI: usa o framebuffer GOP que o GRUB entregou (resolucao fixa).
 * Sem Bochs VBE: VGA modo 13h 320x200.
 */
#include "kthread.h"
#include <stdint.h>
#include "serial.h"
#include "shell.h"
#include "pic.h"
#include "ps2in.h"
#include "reboot.h"
#include "drives.h"
#include "mm.h"
#include "module.h"
#include "wine.h"
#include "kexports.h"
#include "net.h"
#include "sched.h"
int fs_held_by_me(void); /* kexports.c */
#include "irq.h"
#include "visual.h"
#include "prtscr.h"
#include "keymap.h"
#include "clip.h"
#include "bootinfo.h"
#include "fbcon.h"
#include "efistub.h"
#include "xhci.h"
#include "i2chid.h"
#include "vt.h"
#include "env.h"
#include "gpu.h"
#include "wfont.h"
#include "linkext.h"
#include "rec.h"
#include "smp.h"
#include "thermal.h"
#include "c_compiler/sox.h"
const char* sodos_version(void); /* kernel/version.c */

/* As partes do WIN, em video/visual/ (18/12/2026; antes era um arquivo so
 * de 23,7 mil linhas). Continuam uma unidade de compilacao so: cada parte
 * enxerga os static das anteriores e a ordem abaixo importa. Um static
 * usado antes de ser definido precisa de declaracao na parte que o usa.
 * O Makefile e o develop/kbuild/KBUILD.BAT so compilam este arquivo. */
#include "visual/placa.c"           /* PCI, Bochs VBE, VGA (texto e 13h), GOP do UEFI, pixel */
#include "visual/tema.c"            /* temas (TEMAS.EXE), icones .ICN e prato de vidro */
#include "visual/desenho.c"         /* config de video (VIDEOCFG), retangulos e cantos, moldura de vidro, sombra, buffer de tras e quadro */
#include "visual/fonte.c"           /* fonte TrueType dos titulos e rotulos, letras do VGA */
#include "visual/seta.c"            /* PS/2 do mouse, seta da RIT (cursor), areas alteradas para o driver de placa */
#include "visual/tela_api.c"        /* captura da tela (k_win_shot), GPU, seta de hardware, API do mouse, fonte do VGA */
#include "visual/usb_tablet.c"      /* UHCI e o rato absoluto do QEMU (usb-tablet) */
#include "visual/rit.c"             /* RIT (Raw Input Thread) e input_poll */
#include "visual/notepad.c"         /* desktop antigo, NOTEPAD interno e app_* (lista de arquivos) */
#include "visual/command.c"         /* o Command: unidade e pastas, cores das linhas, console, edicao, Tab, desenho */
#include "visual/janelas.c"         /* redimensionar, Gerenciador interno, desenho das janelas wm_*, abrir janelas */
#include "visual/gui_base.c"        /* janelas canvas (k_gui_*): estruturas */
#include "visual/tty.c"             /* tela de texto do programa do Command */
#include "visual/gui.c"             /* janelas canvas (k_gui_*): abrir, pixels, present, teclas, fila, console */
#include "visual/eventos.c"         /* preempcao das janelas de programa, entrada, latencia, gui_event */
#include "visual/dnd.c"             /* arrastar e soltar (k_gui_dnd), janelas a mais de um programa (k_gui_win_*) */
#include "visual/tarefas.c"         /* encerrar programas, aviso de pouca memoria, tarefas do WIN */
#include "visual/icones.c"          /* executar EXE/SOX, icones e arquivos do desktop */
#include "visual/abrir.c"           /* abrir janelas (navegador, video, imagem, fontes...), menu Iniciar */
#include "visual/arraste.c"         /* arraste rapido de janelas */
#include "visual/moldura.c"         /* maximizar, minimizar (botoes), tela cheia, moldura, pintura */
#include "visual/superficie.c"      /* janela com superficie na VRAM (G4d, J2) */
#include "visual/alttab.c"          /* Alt+Tab, chamadas do WINTAB.EXE, ordem z */
#include "visual/box.c"             /* BOX: desenho, icones, arrastar, criar */
#include "visual/box_espaco.c"      /* BOX como espaco de trabalho: fila, entrega, teclado e mouse */
#include "visual/box_menu.c"        /* BOX: menu, arquivo, reabrir programas, dialogos */
#include "visual/barra.c"           /* barra de tarefas e soltar arquivos nela */
#include "visual/bandeja.c"         /* bandeja (Shell_NotifyIconW) */
#include "visual/minimizar.c"       /* minimizar e restaurar */
#include "visual/areas.c"           /* areas de trabalho virtuais, Mostrar desktop */
#include "visual/winmenu.c"         /* tecla Win, LAUNCHER, cliques no titulo, apresentar janelas */
#include "visual/sessao.c"          /* KILL WIN, telas de texto, fim da sessao */
#include "visual/laco.c"            /* o laco do WIN (win_wm_run_u) */
#include "visual/config_api.c"      /* API de configuracao de video, sessao grafica, janela-modelo */
#include "visual/prato_cache.c"     /* cache do prato de vidro dos icones */
