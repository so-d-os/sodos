# c_compiler/Makefile - compilador (cc), linker (link), libc e exemplos.
#   build/  ferramentas do Linux (testes e bootstrap)
#   out/    arquivos que vao para o disco do SO (make disk-files na raiz)
#
# A libc, o CRT0 e o HELLO.EXE saem do nosso cc (long mode).
# gcc -m32 nao roda neste kernel.
LIBC_WITH ?= cc

HOSTCC = gcc
HCFLAGS = -pipe -O2 -g -Wall -Wno-unused-function -I.
B = build
O = out

TGCC = gcc
TGFLAGS = -pipe -m32 -march=i386 -mno-sse -mno-mmx -O2 -ffreestanding -fno-pic -fno-pie \
	-fno-stack-protector -fno-asynchronous-unwind-tables -fno-builtin \
	-fno-tree-loop-distribute-patterns -fno-jump-tables -nostdinc -Iinclude -Wall

# gcc -mx32: long mode + ponteiros 32 bits (ABI do SO). Preferir a -m32.
XGFLAGS = -pipe -mx32 -march=x86-64 -mno-sse -mno-mmx -mno-red-zone -O2 -ffreestanding \
	-fno-pic -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables \
	-fno-builtin -fno-jump-tables -nostdinc -Iinclude -Wall

LINK = $(B)/link
LIBC_SRC = lib/string.c lib/ctype.c lib/stdlib.c lib/stdio.c lib/printf.c lib/divdi.c \
	lib/fpconv.c lib/math.c lib/scanf.c lib/time.c lib/setjmp.c lib/misc.c
ifeq ($(LIBC_WITH),gcc)
LIBC_OBJ = $(patsubst lib/%.c,$(B)/g_%.o,$(LIBC_SRC))
CRT0_SRC_OBJ = $(B)/g_crt0.o
else
LIBC_OBJ = $(patsubst lib/%.c,$(B)/c_%.obj,$(LIBC_SRC))
CRT0_SRC_OBJ = $(B)/c_crt0.obj
endif
HEADERS = $(wildcard include/*.h)

SOXRUN = $(B)/soxrun
HCC = $(B)/cc
CC_SRC = cc/main.c cc/util.c cc/lex.c cc/pp.c cc/type.c cc/parse.c cc/gen.c cc/gen64.c

all: $(LINK) $(SOXRUN) $(HCC) $(O)/KERNEL.IMP $(O)/LIBC.DLL $(O)/CRT0.OBJ $(O)/HELLO.EXE $(O)/CRASHT.EXE $(O)/SOCKT.EXE $(O)/SIGT64.EXE $(O)/FAT32T.EXE \
	$(O)/CC.EXE $(O)/LINK.EXE $(O)/TLS.DLL $(O)/HTTPS.EXE $(O)/GUI.DLL $(O)/IMG.DLL \
	$(O)/BROWSER.EXE $(O)/IMAGEVW.EXE $(O)/VIDPLAY.EXE $(O)/WEBCAMV.EXE $(O)/FONTADV.EXE $(O)/COMMAND.EXE $(O)/HTTPD.EXE \
	$(O)/WIDGETS.EXE $(O)/EXPLORER.EXE $(O)/TASKMGR.EXE $(O)/MEMAVISO.EXE $(O)/NOTEPAD.EXE $(O)/VIDEOCFG.EXE $(O)/TELAS.EXE $(O)/IMGBIG.DLL $(O)/AIPANEL.EXE $(O)/MENUCFG.EXE $(O)/TEMAS.EXE $(O)/TEMAAPL.EXE $(O)/MKTHUMB.EXE $(O)/WINTAB.EXE $(O)/RECORTE.EXE $(O)/WINMENU.EXE $(O)/LAUNCHER.EXE $(O)/LINKEXT.EXE $(O)/DISKSYNC.EXE $(O)/AUTOCLIQ.EXE $(O)/PENDRIVE.EXE $(O)/PLAY.EXE $(O)/HDAVERB.EXE $(O)/GPUTESTE.EXE $(O)/GPUJAN.EXE $(O)/SOMDIAG.EXE \
	$(O)/WGET.EXE $(O)/UNTAR.EXE $(O)/BAT.EXE $(O)/POSIX.DLL $(O)/LIBCX.DLL $(O)/XHELLO.EXE \
	$(O)/TERM.DLL $(O)/TTERM.EXE $(O)/GLIB.DLL $(O)/TGLIB.EXE \
	$(O)/POSIXX.DLL $(O)/MC.EXE $(O)/TOP.EXE $(O)/COBRA.EXE $(O)/WIFI.EXE $(O)/XCOPY.EXE $(O)/GIT.EXE $(O)/MAKE.EXE $(O)/CURL.EXE $(O)/PCILS.EXE $(O)/GPTLS.EXE $(O)/SPART.EXE $(O)/GUARDIAN.EXE $(O)/CHKDISK.EXE $(O)/RECVID.EXE \
	$(O)/AGENT.EXE $(O)/LLAMA.EXE $(O)/FFLAUNCH.EXE $(O)/FFCPU.EXE $(O)/SMPT.EXE $(O)/TROCA.EXE $(O)/TESTKERNEL.EXE $(O)/INSTCHRM.EXE \
	drivers

# GUI.DLL (janela canvas do WIN) e o navegador, em varios arquivos
$(B)/gui_gui.obj: gui/gui.c include/gui.h $(HCC) $(HEADERS) | $(B)
	$(HCC) -c $< -o $@

$(B)/gui_widgets.obj: gui/widgets.c include/widgets.h include/gui.h $(HCC) $(HEADERS) | $(B)
	$(HCC) -c $< -o $@

$(O)/GUI.DLL: $(B)/gui_gui.obj $(B)/gui_widgets.obj $(O)/LIBC.DLL $(LINK)
	$(HCC) -dll -o $@ $(B)/gui_gui.obj $(B)/gui_widgets.obj

$(B)/img_img.obj: img/img.c include/img.h $(HCC) $(HEADERS) | $(B)
	$(HCC) -c $< -o $@

$(O)/IMG.DLL: $(B)/img_img.obj $(O)/LIBC.DLL $(LINK)
	$(HCC) -dll -o $@ $(B)/img_img.obj

# Mesmo decodificador, com IMG_MAXS=1920: papel de parede em resolucao cheia.
$(B)/img_img_big.obj: img/img_big.c img/img.c include/img.h $(HCC) $(HEADERS) | $(B)
	$(HCC) -c $< -o $@

$(O)/IMGBIG.DLL: $(B)/img_img_big.obj $(O)/LIBC.DLL $(LINK)
	$(HCC) -dll -o $@ $(B)/img_img_big.obj

BROWSER_OBJ = $(B)/br_main.obj $(B)/br_url.obj $(B)/br_http.obj $(B)/br_html.obj $(B)/br_js.obj \
	$(B)/br_search.obj $(B)/br_youtube.obj $(B)/br_inflate.obj $(B)/br_cache.obj $(B)/br_docview.obj
$(B)/br_%.obj: browser/%.c browser/browser.h browser/docview.h $(HCC) $(HEADERS) | $(B)
	$(HCC) -c $< -o $@
$(B)/br_cache.obj: browser/cache.cpp browser/cache.h $(HCC) $(HEADERS) | $(B)
	$(HCC) -c $< -o $@

$(O)/BROWSER.EXE: $(BROWSER_OBJ) $(O)/TLS.DLL $(O)/GUI.DLL $(O)/IMG.DLL
	$(HCC) -o $@ $(BROWSER_OBJ) $(O)/TLS.DLL $(O)/GUI.DLL $(O)/IMG.DLL

# miniatura .THM das imagens do desktop (o WIN chama sozinho, sem janela)
$(O)/MKTHUMB.EXE: ../utils/mkthumb.c $(O)/IMG.DLL include/img.h $(HCC) $(HEADERS)
	$(HCC) -o $@ ../utils/mkthumb.c $(O)/IMG.DLL

# visualizador de imagem (utils/image_view.c). Nome 8.3: IMAGEVW.EXE
$(O)/IMAGEVW.EXE: ../utils/image_view.c $(O)/GUI.DLL $(O)/IMGBIG.DLL $(HCC) $(HEADERS)
	$(HCC) -o $@ ../utils/image_view.c $(O)/GUI.DLL $(O)/IMGBIG.DLL

# Player de video. Nome 8.3: VIDPLAY.EXE
# IMGBIG.DLL (ate 3840 px): com o IMG.DLL (800 px) uma gravacao de tela
# 1920x1200 saia decodificada em 640x400 e ampliada, ilegivel.
$(O)/VIDPLAY.EXE: ../utils/videoplay.c $(O)/GUI.DLL $(O)/IMGBIG.DLL $(HCC) $(HEADERS)
	$(HCC) -o $@ ../utils/videoplay.c $(O)/GUI.DLL $(O)/IMGBIG.DLL

# Webcam ao vivo numa janela (webcam /show). Nome 8.3: WEBCAMV.EXE
$(O)/WEBCAMV.EXE: ../utils/webcamv.c $(O)/GUI.DLL $(O)/IMGBIG.DLL $(HCC) $(HEADERS)
	$(HCC) -o $@ ../utils/webcamv.c $(O)/GUI.DLL $(O)/IMGBIG.DLL

# Fontes avancadas: lista D:\SODOS\FONTS e desenha a frase em TTF.
$(O)/FONTADV.EXE: ../fonts/fontadv.c ../fonts/ttfrast.c ../fonts/ttfrast.h $(O)/GUI.DLL $(HCC) $(HEADERS)
	$(HCC) -o $@ ../fonts/fontadv.c ../fonts/ttfrast.c $(O)/GUI.DLL

# Painel de demonstracao dos widgets (botoes, checks, lista, progresso).
$(O)/WIDGETS.EXE: ../utils/widgets_demo.c $(O)/GUI.DLL include/widgets.h $(HCC) $(HEADERS)
	$(HCC) -o $@ ../utils/widgets_demo.c $(O)/GUI.DLL

# Gerenciador de arquivos do WIN (navegacao entre pastas e unidades).
# Inclui a camada visual do NOTEPAD (utils/winui.c, video/wfont.c).
$(O)/EXPLORER.EXE: ../utils/explorer.c ../utils/winui.c ../video/wfont.c ../video/wfont.h $(O)/GUI.DLL $(HCC) $(HEADERS)
	$(HCC) -o $@ ../utils/explorer.c $(O)/GUI.DLL

# Gerenciador de Processos (afinidade e prioridade por programa, k_sched_ctl)
$(O)/TASKMGR.EXE: ../utils/taskmgr.c ../utils/winui.c ../video/wfont.c ../video/wfont.h $(O)/GUI.DLL $(HCC) $(HEADERS)
	$(HCC) -o $@ ../utils/taskmgr.c $(O)/GUI.DLL

# Aviso de pouca memoria: o WIN abre (video/visual.c, mem_aviso_service)
$(O)/MEMAVISO.EXE: ../utils/memaviso.c ../utils/winui.c ../video/wfont.c ../video/wfont.h $(O)/GUI.DLL $(HCC) $(HEADERS)
	$(HCC) -o $@ ../utils/memaviso.c $(O)/GUI.DLL

# Bloco de notas (NOTEPAD.EXE): programa proprio, no estilo do Notepad do
# Windows 10. Inclui o rasterizador TrueType do WIN (video/wfont.c).
$(O)/NOTEPAD.EXE: ../utils/notepad.c ../utils/winui.c ../video/wfont.c ../video/wfont.h $(O)/GUI.DLL $(HCC) $(HEADERS)
	$(HCC) -o $@ ../utils/notepad.c $(O)/GUI.DLL

# Configurador de tela: modelo retro/avancado, cor e imagem de fundo.
$(O)/VIDEOCFG.EXE: ../utils/video_cfg.c $(O)/GUI.DLL $(O)/IMGBIG.DLL include/widgets.h $(HCC) $(HEADERS)
	$(HCC) -o $@ ../utils/video_cfg.c $(O)/GUI.DLL $(O)/IMGBIG.DLL

# configurador das duas telas (duplicado/estendido): utils/telas_cfg.c
$(O)/TELAS.EXE: ../utils/telas_cfg.c $(O)/GUI.DLL include/widgets.h $(HCC) $(HEADERS)
	$(HCC) -o $@ ../utils/telas_cfg.c $(O)/GUI.DLL

# Prompt de comando. A janela preta e desenhada pelo WIN; o EXE abre outra copia.
$(O)/COMMAND.EXE: examples/command.c $(HCC) $(HEADERS)
	$(HCC) -o $@ examples/command.c

# Atalho do Firefox no desktop (vai como FIREFOX.EXE): abre D:\APPS\FIREFOX\FIREFOX.EXE.
$(O)/FFLAUNCH.EXE: ../utils/fflaunch.c $(HCC) $(HEADERS)
	$(HCC) -o $@ ../utils/fflaunch.c

$(O)/FFCPU.EXE: ../utils/ffcpu.c $(HCC) $(HEADERS)
	$(HCC) -o $@ ../utils/ffcpu.c

$(O)/HTTPD.EXE: examples/httpd.c $(HCC) $(HEADERS)
	$(HCC) -o $@ examples/httpd.c

# TLS.DLL: cliente TLS 1.3, compilado pelo nosso cc
TLS_OBJ = $(B)/tls_tls.obj $(B)/tls_crypto.obj $(B)/tls_p256-m.obj \
	$(B)/tls_p384.obj $(B)/tls_x509.obj $(B)/tls_roots.obj
$(B)/tls_%.obj: tls/%.c tls/crypto.h tls/x509.h tls/tlsport.h include/tls.h $(HCC) $(HEADERS) | $(B)
	$(HCC) -c $< -o $@

$(O)/TLS.DLL: $(TLS_OBJ) $(O)/LIBC.DLL $(LINK)
	$(HCC) -dll -o $@ $(TLS_OBJ)

$(O)/HTTPS.EXE: examples/https.c $(O)/TLS.DLL $(HCC) $(HEADERS)
	$(HCC) -o $@ examples/https.c $(O)/TLS.DLL

# teste da interface reentrante: varias conexoes TLS ao mesmo tempo
$(O)/TLSMULTI.EXE: examples/tlsmulti.c $(O)/TLS.DLL $(HCC) $(HEADERS)
	$(HCC) -o $@ examples/tlsmulti.c $(O)/TLS.DLL

$(O)/WGET.EXE: examples/wget.c $(O)/TLS.DLL $(HCC) $(HEADERS) $(O)/KERNEL.IMP
	$(HCC) -o $@ examples/wget.c $(O)/TLS.DLL

# UNTAR.EXE: extrai os pacotes .tar (partes .000, .001...) do STARTUP.BAT
$(O)/UNTAR.EXE: examples/untar.c $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ examples/untar.c

$(O)/AGENT.EXE: agent/agent.c $(O)/TLS.DLL $(HCC) $(HEADERS) $(O)/KERNEL.IMP
	$(HCC) -o $@ agent/agent.c $(O)/TLS.DLL

$(O)/BAT.EXE: examples/bat.c $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ examples/bat.c

# LLAMA.EXE: LLM GGUF local. gcc -mx32 com SSE2 (o kernel liga o SSE).
LLGFLAGS = $(filter-out -mno-sse -mno-mmx -O2,$(XGFLAGS)) -msse2 -O3 -fno-math-errno
$(B)/x_llama.o: llama/llama.c $(HEADERS) | $(B)
	$(HOSTCC) $(LLGFLAGS) -c $< -o $@
$(O)/LLAMA.EXE: $(B)/x_crt0.o $(B)/x_llama.o $(O)/LIBCX.DLL $(LINK) $(O)/KERNEL.IMP
	$(LINK) /out:$@ $(B)/x_crt0.o $(B)/x_llama.o $(O)/LIBCX.DLL $(O)/KERNEL.IMP

# posix-lite: subset POSIX sobre k_* (port MC)
$(B)/posix_posix.obj: ../libs/posix-lite/posix.c include/unistd.h include/dirent.h \
		include/fcntl.h include/sys/stat.h include/sys/types.h $(HCC) $(HEADERS) | $(B)
	$(HCC) -c ../libs/posix-lite/posix.c -o $@

$(O)/POSIX.DLL: $(B)/posix_posix.obj $(O)/LIBC.DLL $(LINK)
	$(HCC) -dll -o $@ $(B)/posix_posix.obj

# gcc -mx32 -> ELF -> SOX. CRT0/LIBCX em SysV (compativel com k_* e com o gcc).
# LIBC.DLL do cc continua para apps do cc (ABI de pilha).
XLIBC_OBJ = $(patsubst lib/%.c,$(B)/x_%.o,$(LIBC_SRC))
$(B)/x_%.o: lib/%.c $(HEADERS) | $(B)
	$(HOSTCC) $(XGFLAGS) -c $< -o $@
$(B)/x_crt0.o: lib/crt0.c $(HEADERS) | $(B)
	$(HOSTCC) $(XGFLAGS) -c $< -o $@
$(B)/x_hello.o: examples/xhello.c $(HEADERS) | $(B)
	$(HOSTCC) $(XGFLAGS) -c $< -o $@
$(O)/LIBCX.DLL: $(XLIBC_OBJ) $(O)/KERNEL.IMP $(LINK)
	$(LINK) /dll /exportall /out:$@ $(XLIBC_OBJ) $(O)/KERNEL.IMP
$(O)/XHELLO.EXE: $(B)/x_crt0.o $(B)/x_hello.o $(O)/LIBCX.DLL $(LINK) $(O)/KERNEL.IMP
	$(LINK) /out:$@ /map $(B)/x_crt0.o $(B)/x_hello.o $(O)/LIBCX.DLL $(O)/KERNEL.IMP

# term shim (ncurses subset) — gcc -mx32
$(B)/x_term.o: ../libs/term/term.c include/curses.h $(HEADERS) | $(B)
	$(HOSTCC) $(XGFLAGS) -c ../libs/term/term.c -o $@
$(O)/TERM.DLL: $(B)/x_term.o $(O)/LIBCX.DLL $(LINK) $(O)/KERNEL.IMP
	$(LINK) /dll /exportall /out:$@ $(B)/x_term.o $(O)/LIBCX.DLL $(O)/KERNEL.IMP
$(B)/x_tterm.o: examples/tterm.c include/curses.h $(HEADERS) | $(B)
	$(HOSTCC) $(XGFLAGS) -c examples/tterm.c -o $@
$(O)/TTERM.EXE: $(B)/x_crt0.o $(B)/x_tterm.o $(O)/TERM.DLL $(O)/LIBCX.DLL $(LINK)
	$(LINK) /out:$@ $(B)/x_crt0.o $(B)/x_tterm.o $(O)/TERM.DLL $(O)/LIBCX.DLL $(O)/KERNEL.IMP

# glib subset — gcc -mx32
$(B)/x_glib.o: ../libs/glib/glib.c include/glib.h $(HEADERS) | $(B)
	$(HOSTCC) $(XGFLAGS) -c ../libs/glib/glib.c -o $@
$(O)/GLIB.DLL: $(B)/x_glib.o $(O)/LIBCX.DLL $(LINK) $(O)/KERNEL.IMP
	$(LINK) /dll /exportall /out:$@ $(B)/x_glib.o $(O)/LIBCX.DLL $(O)/KERNEL.IMP
$(B)/x_tglib.o: examples/tglib.c include/glib.h $(HEADERS) | $(B)
	$(HOSTCC) $(XGFLAGS) -c examples/tglib.c -o $@
$(O)/TGLIB.EXE: $(B)/x_crt0.o $(B)/x_tglib.o $(O)/GLIB.DLL $(O)/LIBCX.DLL $(LINK)
	$(LINK) /out:$@ $(B)/x_crt0.o $(B)/x_tglib.o $(O)/GLIB.DLL $(O)/LIBCX.DLL $(O)/KERNEL.IMP

# POSIX SysV (gcc -mx32)
$(B)/x_posix.o: ../libs/posix-lite/posix.c include/unistd.h include/dirent.h \
		include/fcntl.h include/sys/stat.h $(HEADERS) | $(B)
	$(HOSTCC) $(XGFLAGS) -c ../libs/posix-lite/posix.c -o $@
$(O)/POSIXX.DLL: $(B)/x_posix.o $(O)/LIBCX.DLL $(LINK) $(O)/KERNEL.IMP
	$(LINK) /dll /exportall /out:$@ $(B)/x_posix.o $(O)/LIBCX.DLL $(O)/KERNEL.IMP

# MC.EXE (../mc): file manager de dois paineis, so com LIBC.DLL. No SO o
# BUILD.BAT da pasta compila os mesmos fontes com o CC.EXE.
MC_SRC = ../mc/mc.c ../mc/scr.c ../mc/panel.c ../mc/ops.c ../mc/view.c
$(O)/MC.EXE: $(MC_SRC) ../mc/mc.h $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ $(MC_SRC)

# TOP.EXE (../top): programas e mapa da memoria no padrao do SPECIAL. BUILD.BAT idem.
TOP_SRC = ../top/top.c ../top/tela.c ../top/dados.c ../top/procs.c ../top/mapa.c ../top/video.c ../top/cpu.c ../top/temp.c ../top/kernel.c
$(O)/TOP.EXE: $(TOP_SRC) ../top/top.h $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ $(TOP_SRC)

# COBRA.EXE (../cobra): jogo da cobrinha em modo texto. BUILD.BAT idem.
$(O)/COBRA.EXE: ../cobra/cobra.cpp $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ ../cobra/cobra.cpp

# WIFI.EXE (../wifi): as redes do WIFI.CFG numa tela no padrao do TOP.
# Modo texto, so KERNEL e LIBC.DLL (sem GUI.DLL). BUILD.BAT idem.
$(O)/WIFI.EXE: ../wifi/wifi.cpp $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ ../wifi/wifi.cpp

# XCOPY.EXE (../cmd/xcopy): copia arquivos e arvores de pastas. BUILD.BAT idem.
$(O)/XCOPY.EXE: ../cmd/xcopy/xcopy.cpp $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ ../cmd/xcopy/xcopy.cpp

# GIT.EXE (../git): clone/pull raso por HTTPS ou SSH, status, log, add, commit, diff e push. BUILD.BAT idem.
# O SSH usa o crypto.c do TLS (SHA-256, HMAC, X25519) compilado junto.
GIT_SRC = ../git/git.c ../git/http.c ../git/ssh.c ../git/sshcrypt.c tls/crypto.c ../git/pack.c ../git/sha1.c ../git/zinf.c
$(O)/GIT.EXE: $(GIT_SRC) ../git/git.h ../git/sshcrypt.h tls/crypto.h $(O)/TLS.DLL $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ $(GIT_SRC) $(O)/TLS.DLL

# MAKE.EXE (../../develop/make): port do pdpmake. As receitas rodam no prompt
# (__so_shell da libc); stat e opendir vem da POSIX.DLL. BUILD.BAT idem.
MAKE_DIR = ../../develop/make
MAKE_SRC = $(addprefix $(MAKE_DIR)/,main.c input.c macro.c make.c modtime.c \
	rules.c target.c utils.c check.c sodos.c)
$(O)/MAKE.EXE: $(MAKE_SRC) $(MAKE_DIR)/make.h $(MAKE_DIR)/sodos.h $(O)/POSIX.DLL $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ $(MAKE_SRC) $(O)/POSIX.DLL

# CURL.EXE (../../develop/CURL): cliente HTTP/HTTPS no estilo do curl, pela
# TLS.DLL. O BUILD.BAT e o MAKEFILE da pasta fazem o mesmo dentro do SODOS.
CURL_DIR = ../../develop/CURL
$(O)/CURL.EXE: $(CURL_DIR)/CURL.C $(O)/TLS.DLL $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ $(CURL_DIR)/CURL.C $(O)/TLS.DLL

# PANEL.EXE (../../develop/PANEL): painel de IA docado a direita, no estilo do
# AIPANEL, com rolagem, sessoes salvas e anexos. Inclui o agent/ai_client.c
# (fonte unica, como o AIPANEL); o -I agent/ acha o arquivo no build do host e
# no SODOS o install/componentes/src.lst copia o AI_CLIENT.C para a pasta.
# TLS carregado com k_dll_load em tempo de execucao (o linker do SODOS nao
# consegue GUI.DLL + TLS.DLL no mesmo EXE).
PANEL_DIR = ../../develop/PANEL
$(O)/PANEL.EXE: $(PANEL_DIR)/PANEL.C agent/ai_client.c $(O)/GUI.DLL $(O)/IMG.DLL $(O)/TLS.DLL include/widgets.h include/img.h include/ai_client.h $(HCC) $(HEADERS) $(O)/KERNEL.IMP
	$(HCC) -o $@ $(PANEL_DIR)/PANEL.C -I agent/ $(O)/GUI.DLL $(O)/IMG.DLL

# PCILS.EXE e GPTLS.EXE (../../develop/DISCO): controladores de disco no PCI e
# particoes do NVMe, so leitura. O BUILD.BAT e o MAKEFILE da pasta fazem o mesmo.
DISCO_DIR = ../../develop/DISCO
$(O)/PCILS.EXE: $(DISCO_DIR)/PCILS.C $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ $(DISCO_DIR)/PCILS.C
$(O)/GPTLS.EXE: $(DISCO_DIR)/GPTLS.C $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ $(DISCO_DIR)/GPTLS.C

# GUARDIAN.EXE (../../develop/guardian): vigia a memoria (arena baixa, HIMEM,
# programas do WINE) e grava em D:\LOG\GUARDIAN para achar travamentos.
GUARDIAN_DIR = ../../develop/guardian
$(O)/GUARDIAN.EXE: $(GUARDIAN_DIR)/GUARDIAN.C $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ $(GUARDIAN_DIR)/GUARDIAN.C

# SPART.EXE (../../develop/SPART): particionador e montador no padrao do TOP.
# O BUILD.BAT e o MAKEFILE da pasta fazem o mesmo dentro do SODOS.
SPART_DIR = ../../develop/SPART
SPART_SRC = $(addprefix $(SPART_DIR)/,SPART.C TELA.C DISCO.C GRAVA.C PARTES.C MONTA.C)
$(O)/SPART.EXE: $(SPART_SRC) $(SPART_DIR)/SPART.H $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ $(SPART_SRC)

# CHKDISK.EXE (../../develop/chkdisk): verifica um volume FAT12/16/32 (o D:,
# particao de SSD NVMe ou imagem) e lista os problemas; so le.
CHKDISK_DIR = ../../develop/chkdisk
CHKDISK_SRC = $(addprefix $(CHKDISK_DIR)/,CHKDISK.C FONTE.C VERIFICA.C)
$(O)/CHKDISK.EXE: $(CHKDISK_SRC) $(CHKDISK_DIR)/CHKDISK.H $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ $(CHKDISK_SRC)

# RECVID.EXE (../../develop/RECVID): grava tela, janela ou webcam com o som.
# Com o libvpx, o libopus e o FFmpeg em develop/FFMPEG/SODOS64/OUT sai o de 64
# bits (BUILD64.SH), que grava MKV (VP9 + Opus). Sem eles, o do nosso cc, que so
# grava AVI (MJPEG + PCM); o BUILD.BAT e o MAKEFILE da pasta fazem esse.
RECVID_DIR = ../../develop/RECVID
RECVID_SRC = $(addprefix $(RECVID_DIR)/,MAIN.C CONTROLE.C GRAVA.C RECTELA.C RECWEBCM.C RECAUDIO.C RECVIDEO.C JPEG.C FAIXAS.C RELOGIO.C)
RECVID_LIB = ../../develop/FFMPEG/SODOS64/OUT/lib
ifneq ($(and $(wildcard $(RECVID_LIB)/libvpx.a),$(wildcard $(RECVID_LIB)/libopus.a),$(wildcard $(RECVID_LIB)/libavcodec.a)),)
$(O)/RECVID.EXE: $(RECVID_SRC) $(RECVID_DIR)/RECMKV.C $(RECVID_DIR)/RECVP9.C $(RECVID_DIR)/RECVID.H $(RECVID_DIR)/BUILD64.SH $(O)/KERNEL.IMP
	sh $(RECVID_DIR)/BUILD64.SH $@
else
$(O)/RECVID.EXE: $(RECVID_SRC) $(RECVID_DIR)/RECVID.H $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ $(RECVID_SRC)
endif

$(HCC): $(CC_SRC) cc/cc.h sox.h | $(B)
	$(HOSTCC) $(HCFLAGS) -o $@ $(CC_SRC)

# hello compilado pelo nosso cc (o HELLO.EXE acima e do gcc)
$(B)/hello.obj: examples/hello.c $(HCC) $(HEADERS)
	$(HCC) -c examples/hello.c -o $@

$(O)/HELLO2.EXE: $(B)/hello.obj $(O)/CRT0.OBJ $(O)/LIBC.DLL $(LINK)
	$(LINK) /out:$@ /map $(O)/CRT0.OBJ $(B)/hello.obj $(O)/LIBC.DLL $(O)/KERNEL.IMP

$(B) $(O):
	mkdir -p $@

$(LINK): link/link.c sox.h | $(B)
	$(HOSTCC) $(HCFLAGS) -o $@ link/link.c

# ---- SOX2 / ABI LP64 (primeiro marco) ----
LINK64 = $(B)/link64
CRT64 = $(B)/x_crt0_64.o

$(LINK64): link/link64.c sox.h | $(B)
	$(HOSTCC) $(HCFLAGS) -o $@ link/link64.c

$(CRT64): lib/crt0_64.S | $(B)
	gcc -m64 -c $< -o $@

$(B)/hello64.o: lib/hello64.c | $(B)
	gcc -m64 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -mno-red-zone \
	  -mcmodel=large -nostdinc -isystem include -c $< -o $@

$(O)/HELLO64.EXE: $(CRT64) $(B)/hello64.o $(LINK64) $(O)/KERNEL.IMP
	$(LINK64) /out:$@ $(CRT64) $(B)/hello64.o $(O)/KERNEL.IMP

hello64: $(O)/HELLO64.EXE

# Drivers de placa de video (docs/GPU.md): DLL SOX2 que roda no contexto do
# kernel, entao sem SSE, sem red zone e sem libc. Ficam em out/DRV para o
# disk-files levar a D:\SODOS\DRV (e nao a raiz do D:).
DRV = $(O)/DRV
DRVCC = gcc -pipe -m64 -O2 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -mno-red-zone \
	-mno-sse -mno-mmx -mcmodel=large -fno-asynchronous-unwind-tables \
	-fno-tree-loop-distribute-patterns -I../video

$(DRV):
	mkdir -p $@

$(B)/drv_gputest.o: ../drivers/gputest/gputest.c ../video/gpu.h | $(B)
	$(DRVCC) -c $< -o $@
$(B)/drv_gpufail.o: ../drivers/gputest/gputest.c ../video/gpu.h | $(B)
	$(DRVCC) -DGPU_FALHA=20 -c $< -o $@

$(DRV)/GPUTEST.DLL: $(B)/drv_gputest.o $(LINK64) | $(DRV)
	$(LINK64) /dll /export:gpu_driver /out:$@ $(B)/drv_gputest.o
$(DRV)/GPUFAIL.DLL: $(B)/drv_gpufail.o $(LINK64) | $(DRV)
	$(LINK64) /dll /export:gpu_driver /out:$@ $(B)/drv_gpufail.o

$(B)/drv_virtgpu.o: ../drivers/virtgpu/virtgpu.c ../video/gpu.h | $(B)
	$(DRVCC) -c $< -o $@
$(DRV)/VIRTGPU.DLL: $(B)/drv_virtgpu.o $(LINK64) | $(DRV)
	$(LINK64) /dll /export:gpu_driver /out:$@ $(B)/drv_virtgpu.o

$(B)/drv_amdgop.o: ../drivers/amdgop/amdgop.c ../video/gpu.h | $(B)
	$(DRVCC) -c $< -o $@
$(DRV)/AMDGOP.DLL: $(B)/drv_amdgop.o $(LINK64) | $(DRV)
	$(LINK64) /dll /export:gpu_driver /out:$@ $(B)/drv_amdgop.o

$(B)/drv_amdcur.o: ../drivers/amdgop/amdgop.c ../video/gpu.h | $(B)
	$(DRVCC) -DAMD_CURSOR -c $< -o $@
$(DRV)/AMDCUR.DLL: $(B)/drv_amdcur.o $(LINK64) | $(DRV)
	$(LINK64) /dll /export:gpu_driver /out:$@ $(B)/drv_amdcur.o

# AMDSMC.DLL: AMDCUR + carga do firmware do SMU da RX 570 (docs/GPU.md, etapa C2).
$(B)/drv_amdsmc.o: ../drivers/amdgop/amdgop.c ../drivers/amdgop/vbios.c ../video/gpu.h | $(B)
	$(DRVCC) -DAMD_SMC -c $< -o $@
$(DRV)/AMDSMC.DLL: $(B)/drv_amdsmc.o $(LINK64) | $(DRV)
	$(LINK64) /dll /export:gpu_driver /out:$@ $(B)/drv_amdsmc.o

# AMDSDMA.DLL: AMDSMC + motor de copia SDMA0 da RX 570 (docs/GPU.md, etapa E).
$(B)/drv_amdsdma.o: ../drivers/amdgop/amdgop.c ../drivers/amdgop/vbios.c ../video/gpu.h | $(B)
	$(DRVCC) -DAMD_SDMA -c $< -o $@
$(DRV)/AMDSDMA.DLL: $(B)/drv_amdsdma.o $(LINK64) | $(DRV)
	$(LINK64) /dll /export:gpu_driver /out:$@ $(B)/drv_amdsdma.o

# AMDDUAL.DLL: AMDSDMA + segunda tela em espelho pelo AtomBIOS (docs/GPU.md,
# etapa M). Os .c incluidos pelo amdgop.c entram como dependencia.
$(B)/drv_amddual.o: ../drivers/amdgop/amdgop.c ../drivers/amdgop/vbios.c ../drivers/amdgop/atom.c ../drivers/amdgop/tela2.c ../video/gpu.h | $(B)
	$(DRVCC) -DAMD_TELA2 -c $< -o $@
$(DRV)/AMDDUAL.DLL: $(B)/drv_amddual.o $(LINK64) | $(DRV)
	$(LINK64) /dll /export:gpu_driver /out:$@ $(B)/drv_amddual.o

# AMDGFX.DLL: AMDDUAL + motor grafico GFX 8 (RLC, CP, anel GFX 0, fence EOP e
# IB) com os microcodigos carregados pelo SMU (docs/GPU.md, etapa F).
$(B)/drv_amdgfx.o: ../drivers/amdgop/amdgop.c ../drivers/amdgop/vbios.c ../drivers/amdgop/atom.c ../drivers/amdgop/tela2.c ../drivers/amdgop/gfx8.c ../drivers/amdgop/clearstate_vi.h ../video/gpu.h | $(B)
	$(DRVCC) -DAMD_TELA2 -DAMD_GFX -c $< -o $@
$(DRV)/AMDGFX.DLL: $(B)/drv_amdgfx.o $(LINK64) | $(DRV)
	$(LINK64) /dll /export:gpu_driver /out:$@ $(B)/drv_amdgfx.o

# FAT32.DLL (fs/fsdrv.h): leitura de FAT32, carregado so quando o kernel
# acha uma unidade FAT32 (pendrive em U:, mount).
$(B)/drv_fat32.o: ../drivers/fat32/fat32.c ../fs/fsdrv.h | $(B)
	$(DRVCC) -I../fs -c $< -o $@
$(DRV)/FAT32.DLL: $(B)/drv_fat32.o $(LINK64) | $(DRV)
	$(LINK64) /dll /export:fs_driver /out:$@ $(B)/drv_fat32.o

# NTFS.DLL (fs/fsdrv.h): leitura de NTFS, somente leitura; carregado so quando
# uma unidade NTFS e montada (mount nvme, particao 0x07). Teste no Linux:
# drivers/ntfs/ntfstest.c.
$(B)/drv_ntfs.o: ../drivers/ntfs/ntfs.c ../fs/fsdrv.h | $(B)
	$(DRVCC) -I../fs -c $< -o $@
$(DRV)/NTFS.DLL: $(B)/drv_ntfs.o $(LINK64) | $(DRV)
	$(LINK64) /dll /export:fs_driver /out:$@ $(B)/drv_ntfs.o

# LINKEXT.DLL (kernel/linkext.h): associacao de extensoes, carregado so com
# SET LINKEXT=1 (PATHSODOS\DRV ou D:\SODOS\DRV).
$(B)/drv_linkext.o: ../drivers/linkext/linkext.c ../kernel/linkext.h | $(B)
	$(DRVCC) -I../kernel -c $< -o $@
$(DRV)/LINKEXT.DLL: $(B)/drv_linkext.o $(LINK64) | $(DRV)
	$(LINK64) /dll /export:linkext_driver /out:$@ $(B)/drv_linkext.o

# REC.DLL (kernel/rec.h): indicador REC e capturas da gravacao de tela;
# carregado so enquanto um programa grava (k_rec(K_REC_LIGA)).
$(B)/drv_rec.o: ../drivers/rec/rec.c ../kernel/rec.h | $(B)
	$(DRVCC) -I../kernel -c $< -o $@
$(DRV)/REC.DLL: $(B)/drv_rec.o $(LINK64) | $(DRV)
	$(LINK64) /dll /export:rec_driver /out:$@ $(B)/drv_rec.o

# AUDIO.DLL (kernel/audio.h): driver HD Audio, carregado so com SET AUDIO=1
# (PATHSODOS\DRV ou D:\SODOS\DRV). docs/AUDIO.md.
$(B)/drv_audio.o: ../drivers/audio/hda.c ../kernel/audio.h | $(B)
	$(DRVCC) -I../kernel -c $< -o $@
$(DRV)/AUDIO.DLL: $(B)/drv_audio.o $(LINK64) | $(DRV)
	$(LINK64) /dll /export:audio_driver /out:$@ $(B)/drv_audio.o

drivers: $(DRV)/LINKEXT.DLL $(DRV)/REC.DLL $(DRV)/AUDIO.DLL $(DRV)/FAT32.DLL $(DRV)/NTFS.DLL $(DRV)/GPUTEST.DLL $(DRV)/GPUFAIL.DLL $(DRV)/VIRTGPU.DLL $(DRV)/AMDGOP.DLL $(DRV)/AMDCUR.DLL $(DRV)/AMDSMC.DLL $(DRV)/AMDSDMA.DLL $(DRV)/AMDDUAL.DLL $(DRV)/AMDGFX.DLL

# LIBCX64 estatica: mesma libc, compilada -m64, ligada no HELLO64C.
LIBC64_SRC = string ctype stdlib stdio printf scanf fpconv math time misc sigfault64 wchar setjmp64 ctors64
LIBC64_OBJ = $(patsubst %,$(B)/x64_%.o,$(LIBC64_SRC))

# -O2: sem ele a libc inteira do FIREFOX.EXE saia em -O0 (memcpy era 16% da
# CPU carregando o Google). -fno-tree-loop-distribute-patterns: o gcc trocaria
# os lacos do memcpy/memset por chamadas a eles mesmos.
$(B)/x64_%.o: lib/%.c | $(B)
	gcc -m64 -O2 -fno-strict-aliasing -fno-tree-loop-distribute-patterns -ffreestanding -fno-pic -fno-pie -fno-stack-protector -mno-red-zone \
	  -mcmodel=large -mstackrealign -fno-asynchronous-unwind-tables -nostdinc -isystem include -c $< -o $@

$(B)/x_crt0_64libc.o: lib/crt0.c | $(B)
	gcc -m64 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -mno-red-zone \
	  -mcmodel=large -fno-asynchronous-unwind-tables -nostdinc -isystem include -c $< -o $@

$(B)/hello64c.o: lib/hello64c.c | $(B)
	gcc -m64 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -mno-red-zone \
	  -mcmodel=large -fno-asynchronous-unwind-tables -nostdinc -isystem include -c $< -o $@

$(O)/HELLO64C.EXE: $(B)/x_crt0_64libc.o $(B)/hello64c.o $(LIBC64_OBJ) $(LINK64) $(O)/KERNEL.IMP
	$(LINK64) /out:$@ $(B)/x_crt0_64libc.o $(B)/hello64c.o $(LIBC64_OBJ) $(O)/KERNEL.IMP

hello64c: $(O)/HELLO64C.EXE

# SIGT64: excecoes da CPU como sinais (k_fault_entry + lib/sigfault64.c).
$(B)/sigt64.o: examples/sigt64.c | $(B)
	gcc -m64 -O2 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -mno-red-zone \
	  -mcmodel=large -fno-asynchronous-unwind-tables -nostdinc -isystem include -c $< -o $@

$(O)/SIGT64.EXE: $(B)/x_crt0_64libc.o $(B)/sigt64.o $(LIBC64_OBJ) $(LINK64) $(O)/KERNEL.IMP
	$(LINK64) /out:$@ $(B)/x_crt0_64libc.o $(B)/sigt64.o $(LIBC64_OBJ) $(O)/KERNEL.IMP

sigt64: $(O)/SIGT64.EXE

# SMPT: threads em varias CPUs (k_thread_* + k_futex_*), ganho sobre 1 thread.
$(B)/smpt.o: examples/smpt.c include/so.h | $(B)
	gcc -m64 -O2 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -mno-red-zone \
	  -mcmodel=large -fno-asynchronous-unwind-tables -nostdinc -isystem include -c $< -o $@

$(O)/SMPT.EXE: $(B)/x_crt0_64libc.o $(B)/smpt.o $(LIBC64_OBJ) $(LINK64) $(O)/KERNEL.IMP
	$(LINK64) /out:$@ $(B)/x_crt0_64libc.o $(B)/smpt.o $(LIBC64_OBJ) $(O)/KERNEL.IMP

# TROCA: troca o kernel e os DLLs do sistema sem reiniciar (../utils/troca.c,
# ../docs/TROCA.md). 64 bits como o SMPT: le os ELF de 64 bits do kernel. Acha
# os k_troca_* com k_dl_sym, entao abre (e avisa) num kernel sem a troca.
$(B)/troca.o: ../utils/troca.c ../utils/testkernel.c ../kernel/troca.h include/so.h | $(B)
	gcc -m64 -O2 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -mno-red-zone \
	  -mcmodel=large -fno-asynchronous-unwind-tables -nostdinc -isystem include -Wall -c $< -o $@

$(O)/TROCA.EXE: $(B)/x_crt0_64libc.o $(B)/troca.o $(LIBC64_OBJ) $(LINK64) $(O)/KERNEL.IMP
	$(LINK64) /out:$@ $(B)/x_crt0_64libc.o $(B)/troca.o $(LIBC64_OBJ) $(O)/KERNEL.IMP

# TESTKERNEL: confere o kernel no ar contra um arquivo de kernel. O TROCA.EXE
# inclui o mesmo ../utils/testkernel.c e roda os testes depois de uma troca.
$(B)/testkernel.o: ../utils/testkernel.c ../kernel/troca.h include/so.h | $(B)
	gcc -m64 -O2 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -mno-red-zone \
	  -mcmodel=large -fno-asynchronous-unwind-tables -nostdinc -isystem include -Wall -c $< -o $@

$(O)/TESTKERNEL.EXE: $(B)/x_crt0_64libc.o $(B)/testkernel.o $(LIBC64_OBJ) $(LINK64) $(O)/KERNEL.IMP
	$(LINK64) /out:$@ $(B)/x_crt0_64libc.o $(B)/testkernel.o $(LIBC64_OBJ) $(O)/KERNEL.IMP

$(SOXRUN): tools/soxrun.c sox.h | $(B)
	$(HOSTCC) -no-pie -fno-pie -mstackrealign -D_FILE_OFFSET_BITS=64 $(HCFLAGS) -o $@ tools/soxrun.c

$(O)/KERNEL.IMP: ../kernel/kexports.c | $(O)
	( echo "LIBRARY KERNEL"; sed -n 's/^ *EXP\(_NOLOCK\)\{0,1\}(\([A-Za-z_0-9]*\)).*/\2/p' $< ) > $@

$(B)/g_%.o: lib/%.c $(HEADERS) | $(B)
	$(TGCC) $(TGFLAGS) -c $< -o $@

$(B)/c_%.obj: lib/%.c $(HCC) $(HEADERS) | $(B)
	$(HCC) -c $< -o $@

$(O)/CRT0.OBJ: $(CRT0_SRC_OBJ) | $(O)
	cp $< $@

$(O)/LIBC.DLL: $(LIBC_OBJ) $(O)/KERNEL.IMP $(LINK)
	$(LINK) /dll /exportall /out:$@ $(LIBC_OBJ) $(O)/KERNEL.IMP

$(B)/g_hello.o: examples/hello.c $(HEADERS) | $(B)
	$(TGCC) $(TGFLAGS) -c $< -o $@

$(O)/HELLO.EXE: $(B)/hello.obj $(O)/CRT0.OBJ $(O)/LIBC.DLL $(LINK)
	$(LINK) /out:$@ /map $(O)/CRT0.OBJ $(B)/hello.obj $(O)/LIBC.DLL $(O)/KERNEL.IMP

# CRASHT.EXE: excecao de proposito, para testar o CRASH.LOG do kernel (isr.c)
$(B)/crasht.obj: examples/crasht.c $(HCC) $(HEADERS)
	$(HCC) -c examples/crasht.c -o $@

$(O)/CRASHT.EXE: $(B)/crasht.obj $(O)/CRT0.OBJ $(O)/LIBC.DLL $(LINK)
	$(LINK) /out:$@ /map $(O)/CRT0.OBJ $(B)/crasht.obj $(O)/LIBC.DLL $(O)/KERNEL.IMP

# SOCKT.EXE: teste dos soquetes k_sock_* (janela de envio, cache DNS); host: tools/sockt_srv.py
$(B)/sockt.obj: examples/sockt.c $(HCC) $(HEADERS)
	$(HCC) -c examples/sockt.c -o $@

$(O)/SOCKT.EXE: $(B)/sockt.obj $(O)/CRT0.OBJ $(O)/LIBC.DLL $(LINK)
	$(LINK) /out:$@ /map $(O)/CRT0.OBJ $(B)/sockt.obj $(O)/LIBC.DLL $(O)/KERNEL.IMP

# FAT32T.EXE: le arquivos/pastas por k_fload/k_fread/k_dir (teste do FAT32.DLL)
$(B)/fat32t.obj: examples/fat32t.c $(HCC) $(HEADERS)
	$(HCC) -c examples/fat32t.c -o $@

$(O)/FAT32T.EXE: $(B)/fat32t.obj $(O)/CRT0.OBJ $(O)/LIBC.DLL $(LINK)
	$(LINK) /out:$@ /map $(O)/CRT0.OBJ $(B)/fat32t.obj $(O)/LIBC.DLL $(O)/KERNEL.IMP

# ---- CC.EXE e LINK.EXE para o SO, compilados pelo nosso cc (estagio 1) ----
CC_OBJ1 = $(patsubst cc/%.c,$(B)/s1_%.obj,$(CC_SRC))

$(B)/s1_%.obj: cc/%.c cc/cc.h sox.h $(HCC) $(HEADERS)
	$(HCC) -I. -c $< -o $@

$(B)/s1_link.obj: link/link.c sox.h $(HCC) $(HEADERS)
	$(HCC) -I. -c $< -o $@

$(O)/CC.EXE: $(CC_OBJ1) $(O)/CRT0.OBJ $(O)/LIBC.DLL $(LINK)
	$(LINK) /out:$@ $(O)/CRT0.OBJ $(CC_OBJ1) $(O)/LIBC.DLL $(O)/KERNEL.IMP

$(O)/LINK.EXE: $(B)/s1_link.obj $(O)/CRT0.OBJ $(O)/LIBC.DLL $(LINK)
	$(LINK) /out:$@ $(O)/CRT0.OBJ $(B)/s1_link.obj $(O)/LIBC.DLL $(O)/KERNEL.IMP

# Estagio 2: CC.EXE (rodando no soxrun, numa pasta igual a raiz do D:)
# recompila o cc; os .OBJ e o CC2.EXE tem que sair identicos ao estagio 1.
OSD = $(B)/os
CC_UP = MAIN UTIL LEX PP TYPE PARSE GEN
selfhost: $(O)/CC.EXE $(O)/LINK.EXE $(SOXRUN)
	rm -rf $(OSD) && mkdir -p $(OSD)
	cp $(O)/CC.EXE $(O)/LINK.EXE $(O)/LIBC.DLL $(O)/CRT0.OBJ $(O)/KERNEL.IMP $(OSD)/
	@for f in include/*.h cc/*.c cc/cc.h sox.h link/link.c examples/hello.c; do \
	  cp $$f $(OSD)/$$(basename $$f | tr a-z A-Z); done
	@for m in $(CC_UP); do \
	  echo "CC.EXE -c $$m.C"; \
	  $(SOXRUN) -C $(OSD) CC.EXE -c $$m.C -o $$m.OBJ || exit 1; \
	  l=$$(echo $$m | tr A-Z a-z); cmp $(OSD)/$$m.OBJ $(B)/s1_$$l.obj || exit 1; \
	done
	$(SOXRUN) -C $(OSD) LINK.EXE /out:CC2.EXE CRT0.OBJ $(addsuffix .OBJ,$(CC_UP)) LIBC.DLL KERNEL.IMP
	cmp $(OSD)/CC2.EXE $(O)/CC.EXE
	$(SOXRUN) -C $(OSD) CC.EXE -v HELLO.C
	$(SOXRUN) -C $(OSD) HELLO.EXE auto-hospedado
	@echo "selfhost ok: CC.EXE compila a si mesmo e gera o mesmo binario"

# tests/t_*.c: compilados pelo cc, linkados e rodados no soxrun
TESTS = $(patsubst tests/%.c,$(B)/%.exe,$(wildcard tests/t_*.c)) \
	$(patsubst tests/%.cpp,$(B)/%.exe,$(wildcard tests/t_*.cpp))

$(B)/%.obj: tests/%.c $(HCC) $(HEADERS)
	$(HCC) -c $< -o $@

# .cpp: o cc liga a sobrecarga pela extensao do fonte
$(B)/%.obj: tests/%.cpp $(HCC) $(HEADERS)
	$(HCC) -c $< -o $@

$(B)/%.exe: $(B)/%.obj $(O)/CRT0.OBJ $(O)/LIBC.DLL $(LINK)
	$(LINK) /out:$@ $(O)/CRT0.OBJ $< $(O)/LIBC.DLL $(O)/KERNEL.IMP

# t_posix precisa de POSIX.DLL (e o DLL no cwd do soxrun)
$(B)/t_posix.exe: $(B)/t_posix.obj $(O)/CRT0.OBJ $(O)/LIBC.DLL $(O)/POSIX.DLL $(LINK)
	$(LINK) /out:$@ $(O)/CRT0.OBJ $< $(O)/LIBC.DLL $(O)/POSIX.DLL $(O)/KERNEL.IMP

$(B)/t_fshare.exe: $(B)/t_fshare.obj $(O)/CRT0.OBJ $(O)/LIBC.DLL $(O)/POSIX.DLL $(LINK)
	$(LINK) /out:$@ $(O)/CRT0.OBJ $< $(O)/LIBC.DLL $(O)/POSIX.DLL $(O)/KERNEL.IMP

test: all $(O)/HELLO2.EXE $(TESTS)
	$(SOXRUN) -C $(O) HELLO2.EXE um "dois tres"
	@for t in $(TESTS); do echo "== $$t"; cp $$t $(O)/TEST.EXE; $(SOXRUN) -C $(O) TEST.EXE || exit 1; done
	$(HCC) -o $(B)/vmain.exe examples/vmain.cpp examples/vec.cpp
	cp $(B)/vmain.exe $(O)/TEST.EXE
	$(SOXRUN) -C $(O) TEST.EXE
	@echo "== XHELLO (gcc -mx32)"
	$(SOXRUN) -C $(O) XHELLO.EXE gcc-x32 ok
	@echo "== TTERM (term shim)"
	$(SOXRUN) -C $(O) TTERM.EXE
	@echo "== TGLIB (glib subset)"
	$(SOXRUN) -C $(O) TGLIB.EXE
	@echo "== MC.EXE auto"
	$(SOXRUN) -C $(O) MC.EXE auto

# Exemplos compilados pelo CC.EXE (como no SO): multi-arquivo e DLL
EXD = $(B)/ex
examples: $(O)/CC.EXE $(O)/LINK.EXE $(SOXRUN)
	rm -rf $(EXD) && mkdir -p $(EXD)
	cp $(O)/CC.EXE $(O)/LINK.EXE $(O)/LIBC.DLL $(O)/CRT0.OBJ $(O)/KERNEL.IMP $(EXD)/
	@for f in include/*.h examples/*.c examples/*.h examples/*.cpp; do \
	  cp $$f $(EXD)/$$(basename $$f | tr a-z A-Z); done
	$(SOXRUN) -C $(EXD) CC.EXE CALC.C CALCOPS.C
	$(SOXRUN) -C $(EXD) CALC.EXE "2*(3+4)" "100/7" "-5+2*-3" "1/0" "2+"
	$(SOXRUN) -C $(EXD) CC.EXE -dll MATHX.C
	$(SOXRUN) -C $(EXD) CC.EXE USEMATH.C MATHX.DLL
	$(SOXRUN) -C $(EXD) USEMATH.EXE
	$(SOXRUN) -C $(EXD) CC.EXE DYNLOAD.C
	$(SOXRUN) -C $(EXD) DYNLOAD.EXE
	! $(SOXRUN) -C $(EXD) DYNLOAD.EXE NADA.DLL
	$(SOXRUN) -C $(EXD) CC.EXE VMAIN.CPP VEC.CPP
	$(SOXRUN) -C $(EXD) VMAIN.EXE
	@echo "examples ok"

# O MAKE.EXE compila a si mesmo no soxrun com o proprio MAKEFILE: build
# completo (igual ao do cc do Linux), segunda chamada sem nada a fazer e
# rebuild de um so fonte. O sleep passa dos 2 s de resolucao da hora da FAT.
MKD = $(B)/mk
maketest: $(O)/MAKE.EXE $(O)/CC.EXE $(O)/LINK.EXE $(SOXRUN)
	rm -rf $(MKD) && mkdir -p $(MKD)/SYS
	cp $(O)/MAKE.EXE $(O)/CC.EXE $(O)/LINK.EXE $(O)/LIBC.DLL $(O)/POSIX.DLL $(O)/CRT0.OBJ $(O)/KERNEL.IMP $(MKD)/
	@for f in include/*.h $(MAKE_DIR)/*.c $(MAKE_DIR)/*.h $(MAKE_DIR)/MAKEFILE; do \
	  cp $$f $(MKD)/$$(basename $$f | tr a-z A-Z); done
	@for f in include/sys/*.h; do cp $$f $(MKD)/SYS/$$(basename $$f | tr a-z A-Z); done
	@mv $(MKD)/MAKE.EXE $(MKD)/MAKE0.EXE
	@sleep 3
	$(SOXRUN) -C $(MKD) MAKE0.EXE
	cmp $(MKD)/MAKE.EXE $(O)/MAKE.EXE
	@sleep 3
	$(SOXRUN) -C $(MKD) MAKE0.EXE | grep -q "is up to date"
	@touch $(MKD)/UTILS.C && sleep 3
	$(SOXRUN) -C $(MKD) MAKE0.EXE -n | grep -q -- "-c utils.c"
	! $(SOXRUN) -C $(MKD) MAKE0.EXE -n | grep -q -- "-c main.c"
	$(SOXRUN) -C $(MKD) MAKE0.EXE
	cmp $(MKD)/MAKE.EXE $(O)/MAKE.EXE
	@echo "maketest ok: MAKE.EXE compila a si mesmo e so refaz o que mudou"

clean:
	rm -rf $(B) $(O)

.PHONY: all clean test selfhost examples maketest

# Configuracao do menu Iniciar: posicao, painel e transparencia.
$(O)/MENUCFG.EXE: ../utils/menu_cfg.c $(O)/GUI.DLL include/widgets.h $(HCC) $(HEADERS)
	$(HCC) -o $@ ../utils/menu_cfg.c $(O)/GUI.DLL

$(O)/TEMAS.EXE: ../utils/temas.c $(O)/GUI.DLL $(O)/IMG.DLL include/widgets.h include/img.h $(HCC) $(HEADERS)
	$(HCC) -o $@ ../utils/temas.c $(O)/GUI.DLL $(O)/IMG.DLL

$(O)/TEMAAPL.EXE: ../utils/temaapl.c $(HCC) $(HEADERS)
	$(HCC) -o $@ ../utils/temaapl.c

# Abrir com: associacao extensao -> programa (LINKEXT.CFG) e SET LINKEXT.
$(O)/LINKEXT.EXE: ../utils/linkext_cfg.c $(O)/GUI.DLL include/widgets.h $(HCC) $(HEADERS)
	$(HCC) -o $@ ../utils/linkext_cfg.c $(O)/GUI.DLL

# Servico SET DISKSYNC=1: Z:\SAVE -> pendrive (o kernel abre na tela Ctrl+F12).
$(O)/DISKSYNC.EXE: ../utils/disksync.c $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ ../utils/disksync.c

# AUTOCLIQ.EXE: roteiro em JSON que abre programas, espera janelas, confere
# cores da tela e clica/digita no WIN (partida: WIN D:\SODOS\AUTOCLIQ.EXE).
$(O)/AUTOCLIQ.EXE: ../utils/autocliq.c $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ ../utils/autocliq.c

# WINTAB.EXE: pilha do Alt+Tab do WIN (\SODOS), roda so enquanto o Alt esta apertado.
$(O)/WINTAB.EXE: ../utils/wintab.c $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ ../utils/wintab.c

# RECORTE.EXE: Ctrl+Shift+S do WIN (\SODOS): marca um pedaco da tela, que vai
# para D:\TEMP\printscreenpartial-*.png e para a area de transferencia.
$(O)/RECORTE.EXE: ../utils/recorte.c $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ ../utils/recorte.c

# LAUNCHER.EXE: menu do botao SODOS com [Launcher] Enabled=1 no WIN.CFG
# (vai para D:\SODOS\SYSTEM\APPS); residente como o WINMENU.
$(O)/LAUNCHER.EXE: ../utils/launcher.c ../video/wfont.c ../video/wfont.h $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ ../utils/launcher.c

# WINMENU.EXE: menu da tecla Win (\SODOS), busca num painel transparente;
# fica residente depois da primeira tecla, como o WINTAB.
$(O)/WINMENU.EXE: ../utils/winmenu.c ../video/wfont.c ../video/wfont.h $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ ../utils/winmenu.c

# PLAY.EXE: toca .WAV pelo som do kernel (SET AUDIO=1; docs/AUDIO.md).
$(O)/PLAY.EXE: ../utils/play.c $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ ../utils/play.c

# HDAVERB.EXE: verbo cru ao codec HD Audio em uso (diagnostico do AUDIO.DLL).
$(O)/HDAVERB.EXE: ../utils/hdaverb.c $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ ../utils/hdaverb.c

# GPUTESTE.EXE: confere o k_gpu (placa 3D para os programas, etapa G1 de docs/GPU.md).
# 64 bits (gcc, como o TROCA): o cc faz ponteiros de 32 bits, e a VRAM vista
# (BAR0, 0xF9_0000_0000 na RX 570) fica acima de 4 GB.
$(B)/gputeste.o: ../utils/gputeste.c include/so.h | $(B)
	gcc -m64 -O2 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -mno-red-zone \
	  -mcmodel=large -fno-asynchronous-unwind-tables -nostdinc -isystem include -Wall -c $< -o $@
$(O)/GPUTESTE.EXE: $(B)/x_crt0_64libc.o $(B)/gputeste.o $(LIBC64_OBJ) $(LINK64) $(O)/KERNEL.IMP
	$(LINK64) /out:$@ $(B)/x_crt0_64libc.o $(B)/gputeste.o $(LIBC64_OBJ) $(O)/KERNEL.IMP

# GPUJAN.EXE: janela com superficie na VRAM (G4d, etapa J2 de docs/GPU.md).
# 64 bits pelo mesmo motivo do GPUTESTE (o ponteiro da VRAM vista).
$(B)/gpujan.o: ../utils/gpujan.c include/so.h | $(B)
	gcc -m64 -O2 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -mno-red-zone \
	  -mcmodel=large -fno-asynchronous-unwind-tables -nostdinc -isystem include -Wall -c $< -o $@
$(O)/GPUJAN.EXE: $(B)/x_crt0_64libc.o $(B)/gpujan.o $(LIBC64_OBJ) $(LINK64) $(O)/KERNEL.IMP
	$(LINK64) /out:$@ $(B)/x_crt0_64libc.o $(B)/gpujan.o $(LIBC64_OBJ) $(O)/KERNEL.IMP

# MCADUMP.EXE: bancos de machine check (MCA) de cada CPU, o rastro de um reset
# por sync flood. 64 bits pelo rdmsr (o cc nao tem asm inline em 32 bits).
$(B)/mcadump.o: ../utils/mcadump.c include/so.h | $(B)
	gcc -m64 -O2 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -mno-red-zone \
	  -mcmodel=large -fno-asynchronous-unwind-tables -nostdinc -isystem include -Wall -c $< -o $@
$(O)/MCADUMP.EXE: $(B)/x_crt0_64libc.o $(B)/mcadump.o $(LIBC64_OBJ) $(LINK64) $(O)/KERNEL.IMP
	$(LINK64) /out:$@ $(B)/x_crt0_64libc.o $(B)/mcadump.o $(LIBC64_OBJ) $(O)/KERNEL.IMP

# PCIAER.EXE: status AER (sticky) de cada placa PCIe, a outra metade do rastro
# de um sync flood. 64 bits pelo rdmsr do MMIO_CONF_BASE.
$(B)/pciaer.o: ../utils/pciaer.c include/so.h | $(B)
	gcc -m64 -O2 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -mno-red-zone \
	  -mcmodel=large -fno-asynchronous-unwind-tables -nostdinc -isystem include -Wall -c $< -o $@
$(O)/PCIAER.EXE: $(B)/x_crt0_64libc.o $(B)/pciaer.o $(LIBC64_OBJ) $(LINK64) $(O)/KERNEL.IMP
	$(LINK64) /out:$@ $(B)/x_crt0_64libc.o $(B)/pciaer.o $(LIBC64_OBJ) $(O)/KERNEL.IMP

# BERT.EXE: Boot Error Record Table do ACPI (erro fatal do boot anterior que o
# firmware guardou antes de limpar os bancos MCA).
$(B)/bert.o: ../utils/bert.c include/so.h | $(B)
	gcc -m64 -O2 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -mno-red-zone \
	  -mcmodel=large -fno-asynchronous-unwind-tables -nostdinc -isystem include -Wall -c $< -o $@
$(O)/BERT.EXE: $(B)/x_crt0_64libc.o $(B)/bert.o $(LIBC64_OBJ) $(LINK64) $(O)/KERNEL.IMP
	$(LINK64) /out:$@ $(B)/x_crt0_64libc.o $(B)/bert.o $(LIBC64_OBJ) $(O)/KERNEL.IMP

# SOMDIAG.EXE: RAM do EC e foto do FCH da AMD (alto-falante mudo no boot frio, docs/AUDIO.md).
$(O)/SOMDIAG.EXE: ../utils/somdiag.c $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ ../utils/somdiag.c

# PENDRIVE.EXE: SCAN/MOUNT/EJECT/DIR/COPY do pendrive (SET PENDRIVE=0 desliga).
$(O)/PENDRIVE.EXE: ../utils/pendrive.c $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ ../utils/pendrive.c

# INSTCHRM.EXE: baixa o Google Chrome do Google e instala em D:\APPS\CHROME
# para o WINE, com o D:\RODACHROME.BAT (wine/docs/06-chrome.md).
$(O)/INSTCHRM.EXE: ../utils/instchrm.c $(O)/TLS.DLL $(HCC) $(HEADERS) $(O)/KERNEL.IMP $(O)/LIBC.DLL
	$(HCC) -o $@ ../utils/instchrm.c $(O)/TLS.DLL

# Painel de IA: janela docada na lateral direita (chat).
# O painel inclui o ai_client.c (fonte unica): um objeto, como no AGENT.
# TLS carregado com k_dll_load em tempo de execucao (o linker do SODOS nao
# consegue GUI.DLL + TLS.DLL no mesmo EXE).
$(O)/AIPANEL.EXE: ../utils/ai_panel.c agent/ai_client.c $(O)/GUI.DLL $(O)/TLS.DLL include/widgets.h include/ai_client.h $(HCC) $(HEADERS) $(O)/KERNEL.IMP
	$(HCC) -o $@ ../utils/ai_panel.c $(O)/GUI.DLL
