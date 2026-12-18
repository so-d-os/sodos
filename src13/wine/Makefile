# wine/Makefile - WINE.DLL (loader PE do SODOS) e EXEs de teste do Windows.
# Rodar no WSL:  make -C wine
#
#   build/WINE.DLL        DLL SOX2; tambem copiado para c_compiler/out/DRV
#                         (o disk-files do Makefile principal leva a D:\SODOS\DRV)
#   build/tests/*.EXE     EXEs PE32+ feitos com o zig (x86_64-windows-gnu)

CC_DIR = ../c_compiler
B = build
LINK64 = $(CC_DIR)/build/link64
KIMP = $(CC_DIR)/out/KERNEL.IMP
ZIG ?= $(HOME)/zig/zig

LIBC64_SRC = string ctype stdlib stdio printf scanf fpconv math time misc wchar sigfault64 setjmp64
LIBC64_OBJ = $(patsubst %,$(CC_DIR)/build/x64_%.o,$(LIBC64_SRC))

# Como a LIBC64: codigo de programa (SSE liberado), modelo large para o link64.
CFLAGS = -pipe -m64 -O2 -fno-strict-aliasing -fno-tree-loop-distribute-patterns -ffreestanding \
  -fno-pic -fno-pie -fno-stack-protector -mno-red-zone -mcmodel=large -mstackrealign \
  -fno-asynchronous-unwind-tables -nostdinc -isystem $(CC_DIR)/include -Wall -Wno-unused-function

SRC = wow64 main pe k32 crt util vm obj exc file sys tables net reg misc crypt wtls winhttp wcab wxml wrpc wsvc winrt pkg zip proc bashbox sig compat user gdi ctl dlg text wfont shell uimisc comctl procmisc sec map safearray ordtab ttf dwrite nt pipe fill profsave picker mf wasapi api32 ucrt kbd mshtml ogl ogl_gen oglu cabinet dotnet winapp winui alpc ntio sspi dshow dsound wic
# Navegador do SODOS (c_compiler/browser) dentro do WINE.DLL: o IE dos programas
# Windows (dll/mshtml.c) monta e desenha as paginas com os mesmos fontes. O
# malloc da libc guarda estado num static (compartilhado pelos processos no
# WINE.DLL): aqui ele vira o wbr_malloc do mshtml.c, no heap do processo.
BRSRC = html url docview
BRDIR = $(CC_DIR)/browser
BRFLAGS = -Dmalloc=wbr_malloc -Dcalloc=wbr_calloc -Drealloc=wbr_realloc -Dfree=wbr_free -Wno-unused-variable
# opengl32 (dll/ogl.c): TinyGL de src13/libs/tinygl, com um contexto por processo
# (TGL_SODOS_CTX) e a memoria no heap do processo (ogl_malloc), porque os dados
# do WINE.DLL sao compartilhados. Ver src13/docs/OPENGL32.md.
TGLDIR = ../libs/tinygl/src
TGLSRC = $(filter-out msghandling,$(patsubst $(TGLDIR)/%.c,%,$(wildcard $(TGLDIR)/*.c)))
TGLFLAGS = -DTGL_SODOS_CTX -Dmalloc=ogl_malloc -Dcalloc=ogl_calloc -Drealloc=ogl_realloc -Dfree=ogl_free \
  -Dexit=ogl_exit -I$(TGLDIR) -w
OBJ = $(patsubst %,$(B)/%.o,$(SRC)) $(patsubst %,$(B)/br_%.o,$(BRSRC)) $(B)/gui_menu.o $(B)/wowk64.o $(B)/wow32bin.o \
  $(patsubst %,$(B)/tgl_%.o,$(TGLSRC))

# ---------- WINE32 (EXEs de 32 bits, docs/07-32bits.md) ----------
# O mesmo codigo em i386, com exc32/wow no lugar do exc e sem o que so serve
# ao Claude/Chromium; vai embutido no WINE.DLL (wow32bin.S).
B32 = build32
CFLAGS32 = -pipe -m32 -malign-double -mincoming-stack-boundary=2 -msse2 -mfpmath=sse -O2 \
  -fno-strict-aliasing -fno-tree-loop-distribute-patterns -ffreestanding -fno-pic -fno-pie \
  -fno-stack-protector -fno-asynchronous-unwind-tables -nostdinc -isystem $(CC_DIR)/include \
  -Wall -Wno-unused-function
SRC32 = $(filter-out exc bashbox mf wasapi dshow picker wow64 api32 kbd winui alpc ntio wrpc wsvc,$(SRC)) exc32 wow w32args api32
LIBC32_SRC = string ctype stdlib stdio printf scanf fpconv math time misc wchar divdi
OBJ32 = $(patsubst %,$(B32)/%.o,$(SRC32)) $(B32)/gui_menu.o $(B32)/wow32.o $(B32)/wowk32.o $(B32)/stub32.o \
  $(patsubst %,$(B32)/libc_%.o,$(LIBC32_SRC)) $(patsubst %,$(B32)/tgl_%.o,$(TGLSRC)) $(patsubst %,$(B32)/br_%.o,$(BRSRC))
SRC_ALL_C = $(wildcard dll/*.c)

# Cliente TLS do SODOS (c_compiler/tls, o mesmo da TLS.DLL) para o WinHTTP
# (dll/winhttp.c, dll/wtls.c): memoria no heap do processo (tls_port_* do
# wtls.c), sem o k_tcp unico e sem as raizes embutidas (vem do CACERT.PEM).
# Ver docs/08-winhttp-tls.md.
TLSDIR = $(CC_DIR)/tls
TLSSRC = tls crypto x509 p256-m p384
TLSFLAGS = -DTLS_PORT_EXTERN -DTLS_NO_KTCP -DTLS_NO_BUILTIN_ROOTS
TLSDEP = $(TLSDIR)/crypto.h $(TLSDIR)/x509.h $(TLSDIR)/tlsport.h $(TLSDIR)/p256-m.h $(TLSDIR)/p384.h \
  $(CC_DIR)/include/tls.h
OBJ += $(patsubst %,$(B)/tls_%.o,$(TLSSRC))
OBJ32 += $(patsubst %,$(B32)/tls_%.o,$(TLSSRC))

$(B)/tls_%.o: $(TLSDIR)/%.c $(TLSDEP) | $(B)
	gcc $(CFLAGS) $(TLSFLAGS) -c $< -o $@

$(B32)/tls_%.o: $(TLSDIR)/%.c $(TLSDEP) | $(B32)
	gcc $(CFLAGS32) $(TLSFLAGS) -c $< -o $@

$(B32):
	mkdir -p $@

$(B32)/%.o: dll/%.c dll/wine_int.h dll/gui_int.h dll/zip.h dll/winrt.h dll/ttf.h ../kernel/wine.h | $(B32)
	gcc $(CFLAGS32) -I../video -c $< -o $@

$(B32)/wfont.o: ../video/wfont.c ../video/wfont.h | $(B32)
	gcc $(CFLAGS32) -DWFONT_LAST=255 -I../video -c $< -o $@

$(B32)/libc_%.o: $(CC_DIR)/lib/%.c | $(B32)
	gcc $(CFLAGS32) -c $< -o $@

$(B32)/tgl_%.o: $(TGLDIR)/%.c $(TGLDIR)/zgl.h $(TGLDIR)/../include/zbuffer.h | $(B32)
	gcc $(CFLAGS32) $(TGLFLAGS) -c $< -o $@

$(B32)/oglu.o: dll/oglu.c dll/wine_int.h $(TGLDIR)/zgl.h | $(B32)
	gcc $(CFLAGS32) -DTGL_SODOS_CTX -I$(TGLDIR) -c $< -o $@

$(B32)/ogl.o: dll/ogl.c dll/wine_int.h dll/gui_int.h $(TGLDIR)/zgl.h | $(B32)
	gcc $(CFLAGS32) -DTGL_SODOS_CTX -I$(TGLDIR) -I../video -c $< -o $@

$(B32)/wow32.o: dll/wow32.S | $(B32)
	gcc -m32 -c $< -o $@

# k_* do WINE32: stubs de 32 bits e o despachante de 64 bits, da mesma lista
$(B32)/wowk32.S $(B)/wowk64.c: scripts/genwow.py $(CC_DIR)/include/so.h $(SRC_ALL_C) | $(B32) $(B)
	python3 scripts/genwow.py $(CC_DIR)/include/so.h $(B32)/wowk32.S $(B)/wowk64.c $(patsubst %,dll/%.c,$(filter-out wfont,$(SRC32))) $(patsubst %,$(CC_DIR)/lib/%.c,$(LIBC32_SRC)) $(patsubst %,$(TLSDIR)/%.c,$(TLSSRC)) $(CC_DIR)/lib/unixdrv.h

$(B32)/wowk32.o: $(B32)/wowk32.S
	gcc -m32 -c $< -o $@

$(B32)/stub32.o: dll/stub32.c dll/wine_int.h | $(B32)
	gcc $(CFLAGS32) -c $< -o $@

$(B32)/WINE32.ELF: $(OBJ32)
	ld -m elf_i386 -pie --no-dynamic-linker -z notext -z norelro --hash-style=sysv -e wow_hdr \
	  -o $@ $(OBJ32) -Map $(B32)/WINE32.MAP

$(B32)/WINE32.BIN: $(B32)/WINE32.ELF
	strip -o $@ $<

$(B)/wowk64.o: $(B)/wowk64.c | $(B)
	gcc $(CFLAGS) -c $< -o $@

$(B)/wow32bin.o: dll/wow32bin.S $(B32)/WINE32.BIN | $(B)
	gcc -m64 -c -DWINE32_BIN='"$(B32)/WINE32.BIN"' $< -o $@

TESTS = HELLOW MSGBOXW WRT KUSER EXPLTEST VMTEST MAPTEST DWTEST FETCH SPAWNTEST PIPETEST GITTEST ARGV0TEST BASHPAR SODOSPAR FSTEST BIGWRITE TZTEST CCHOST
TEST_EXE = $(patsubst %,$(B)/tests/%.EXE,$(TESTS))

all: $(B)/WINE.DLL tests sysdll

# DLLs do Windows que nao sao nucleo: PE de verdade (zig), uma por arquivo,
# instaladas em /d//WINE//SYSTEM32 (make -C wine sysdll-install). O WINE.DLL
# so traz o nucleo (kernel32, ntdll, user32, ole32...).
SYSDLL_STUBS = BCP47LANGS XMLLITE WINDOWSCODECS ROMETADATA D3DCOMPILER_47
SYSDLL = $(patsubst %,$(B)/sysdll/%.DLL,NINPUT WINDOWS.STORAGE WINDOWS.APPLICATIONMODEL $(SYSDLL_STUBS))
SYSDIR ?= /d/WINE/SYSTEM32

sysdll: $(SYSDLL)

$(B)/sysdll:
	mkdir -p $@

$(B)/sysdll/NINPUT.DLL: sysdll/ninput.c | $(B)/sysdll
	$(ZIG) cc -target x86_64-windows-gnu -O2 -s -shared $< -o $@
	rm -f $(B)/sysdll/NINPUT.pdb $(B)/sysdll/NINPUT.lib

# Windows.Storage (ApplicationData): o winrt.c acha as classes Windows.* pelo prefixo
$(B)/sysdll/WINDOWS.STORAGE.DLL: sysdll/windows.storage.c sysdll/wrt.h | $(B)/sysdll
	$(ZIG) cc -target x86_64-windows-gnu -O2 -s -shared $< -o $@
	rm -f $(B)/sysdll/WINDOWS.STORAGE.pdb $(B)/sysdll/WINDOWS.STORAGE.lib

# Windows.ApplicationModel (CoreApplication; no Windows e o twinapi.appcore.dll)
$(B)/sysdll/WINDOWS.APPLICATIONMODEL.DLL: sysdll/windows.applicationmodel.c sysdll/wrt.h | $(B)/sysdll
	$(ZIG) cc -target x86_64-windows-gnu -O2 -s -shared $< -o $@
	rm -f $(B)/sysdll/WINDOWS.APPLICATIONMODEL.pdb $(B)/sysdll/WINDOWS.APPLICATIONMODEL.lib

$(patsubst %,$(B)/sysdll/%.DLL,$(SYSDLL_STUBS)): $(B)/sysdll/%.DLL: sysdll/stubs.c | $(B)/sysdll
	$(ZIG) cc -target x86_64-windows-gnu -O2 -s -shared -DDLL_$* $< -o $@
	rm -f $(B)/sysdll/$*.pdb $(B)/sysdll/$*.lib

sysdll-install: sysdll
	cp $(SYSDLL) $(SYSDIR)/


$(B) $(B)/tests:
	mkdir -p $@

$(B)/%.o: dll/%.c dll/wine_int.h dll/gui_int.h dll/zip.h dll/winrt.h dll/ttf.h ../kernel/wine.h | $(B)
	gcc $(CFLAGS) -I../video -c $< -o $@

$(B)/mshtml.o: dll/mshtml.c $(BRDIR)/docview.h $(BRDIR)/browser.h dll/wine_int.h | $(B)
	gcc $(CFLAGS) -c $< -o $@

$(B)/tgl_%.o: $(TGLDIR)/%.c $(TGLDIR)/zgl.h $(TGLDIR)/../include/zbuffer.h | $(B)
	gcc $(CFLAGS) $(TGLFLAGS) -c $< -o $@

$(B)/oglu.o: dll/oglu.c dll/wine_int.h $(TGLDIR)/zgl.h | $(B)
	gcc $(CFLAGS) -DTGL_SODOS_CTX -I$(TGLDIR) -c $< -o $@

$(B)/ogl.o: dll/ogl.c dll/wine_int.h dll/gui_int.h $(TGLDIR)/zgl.h | $(B)
	gcc $(CFLAGS) -DTGL_SODOS_CTX -I$(TGLDIR) -I../video -c $< -o $@

$(B)/br_%.o: $(BRDIR)/%.c $(BRDIR)/browser.h $(BRDIR)/docview.h | $(B)
	gcc $(CFLAGS) $(BRFLAGS) -c $< -o $@

# o WebBrowser do WPF (ZLauncher do Point Blank) e de 32 bits
$(B32)/mshtml.o: dll/mshtml.c $(BRDIR)/docview.h $(BRDIR)/browser.h dll/wine_int.h | $(B32)
	gcc $(CFLAGS32) -c $< -o $@

$(B32)/br_%.o: $(BRDIR)/%.c $(BRDIR)/browser.h $(BRDIR)/docview.h | $(B32)
	gcc $(CFLAGS32) $(BRFLAGS) -c $< -o $@

# menus (barra e suspensos) comuns do SODOS: c_compiler/gui/menu.c
$(B)/gui_menu.o: $(CC_DIR)/gui/menu.c $(CC_DIR)/gui/menu.h | $(B)
	gcc $(CFLAGS) -DMN_NO_KERNEL -c $< -o $@

$(B32)/gui_menu.o: $(CC_DIR)/gui/menu.c $(CC_DIR)/gui/menu.h | $(B32)
	gcc $(CFLAGS32) -DMN_NO_KERNEL -c $< -o $@

# fonte TrueType: o mesmo rasterizador do WIN, com o Latin-1
$(B)/wfont.o: ../video/wfont.c ../video/wfont.h | $(B)
	gcc $(CFLAGS) -DWFONT_LAST=255 -I../video -c $< -o $@

$(KIMP): ../kernel/kexports.c
	$(MAKE) -C $(CC_DIR) out/KERNEL.IMP

$(LIBC64_OBJ) $(LINK64):
	$(MAKE) -C $(CC_DIR) $(patsubst $(CC_DIR)/%,%,$@)

$(B)/WINE.DLL: $(OBJ) $(LIBC64_OBJ) $(LINK64) $(KIMP)
	$(LINK64) /dll /export:wine_driver /export:wine_dump /export:wine_pid_gone /out:$@ $(OBJ) $(LIBC64_OBJ) $(KIMP)
	mkdir -p $(CC_DIR)/out/DRV
	cp $@ $(CC_DIR)/out/DRV/WINE.DLL

tests: $(TEST_EXE)

$(B)/tests/GITTEST.EXE: tests/gittest.c | $(B)/tests
	$(ZIG) cc -target x86_64-windows-gnu -O2 $< -o $@ -lole32 -lshell32 -luuid
	rm -f $(B)/tests/GITTEST.pdb

$(B)/tests/HELLOW.EXE: tests/hello.c | $(B)/tests
	$(ZIG) cc -target x86_64-windows-gnu -O2 $< -o $@
	rm -f $(B)/tests/HELLOW.pdb

$(B)/tests/MSGBOXW.EXE: tests/msgbox.c | $(B)/tests
	$(ZIG) cc -target x86_64-windows-gnu -O2 $< -o $@ -luser32
	rm -f $(B)/tests/MSGBOXW.pdb

clean:
	rm -rf $(B) $(B32)

.PHONY: all tests clean sysdll sysdll-install

$(B)/tests/WRT.EXE: tests/wrt.c | $(B)/tests
	$(ZIG) cc -target x86_64-windows-gnu -O2 $< -o $@
	rm -f $(B)/tests/WRT.pdb

$(B)/tests/KUSER.EXE: tests/kuser.c | $(B)/tests
	$(ZIG) cc -target x86_64-windows-gnu -O2 $< -o $@
	rm -f $(B)/tests/KUSER.pdb

$(B)/tests/EXPLTEST.EXE: tests/explorer.c | $(B)/tests
	$(ZIG) cc -target x86_64-windows-gnu -O2 $< -o $@
	rm -f $(B)/tests/EXPLTEST.pdb

$(B)/tests/SHOWFOLD.EXE: tests/showfold.c | $(B)/tests
	$(ZIG) cc -target x86_64-windows-gnu -O2 -municode $< -o $@ -lshell32 -lole32
	rm -f $(B)/tests/SHOWFOLD.pdb

$(B)/tests/VMTEST.EXE: tests/vmtest.c | $(B)/tests
	$(ZIG) cc -target x86_64-windows-gnu -O2 $< -o $@
	rm -f $(B)/tests/VMTEST.pdb

$(B)/tests/MAPTEST.EXE: tests/maptest.c | $(B)/tests
	$(ZIG) cc -target x86_64-windows-gnu -O2 $< -o $@
	rm -f $(B)/tests/MAPTEST.pdb

$(B)/tests/DWTEST.EXE: tests/dwtest.c | $(B)/tests
	$(ZIG) cc -target x86_64-windows-gnu -O2 $< -o $@ -ldwrite
	rm -f $(B)/tests/DWTEST.pdb

$(B)/tests/FETCH.EXE: tests/fetch.c | $(B)/tests
	$(ZIG) cc -target x86_64-windows-gnu -O2 $< -o $@ -lws2_32
	rm -f $(B)/tests/FETCH.pdb

$(B)/tests/SPAWNTEST.EXE: tests/spawntest.c | $(B)/tests
	$(ZIG) cc -target x86_64-windows-gnu -O2 $< -o $@
	rm -f $(B)/tests/SPAWNTEST.pdb

$(B)/tests/PIPETEST.EXE: tests/pipetest.c | $(B)/tests
	$(ZIG) cc -target x86_64-windows-gnu -O2 $< -o $@
	rm -f $(B)/tests/PIPETEST.pdb

$(B)/tests/CCHOST.EXE: tests/cchost.c | $(B)/tests
	$(ZIG) cc -target x86_64-windows-gnu -O2 $< -o $@
	rm -f $(B)/tests/CCHOST.pdb

$(B)/tests/ARGV0TEST.EXE: tests/argv0test.c | $(B)/tests
	$(ZIG) cc -target x86_64-windows-gnu -O2 $< -o $@
	rm -f $(B)/tests/ARGV0TEST.pdb

$(B)/tests/BASHPAR.EXE: tests/bashpar.c | $(B)/tests
	$(ZIG) cc -target x86_64-windows-gnu -O2 $< -o $@
	rm -f $(B)/tests/BASHPAR.pdb

$(B)/tests/SODOSPAR.EXE: tests/sodospar.c | $(B)/tests
	$(ZIG) cc -target x86_64-windows-gnu -O2 $< -o $@
	rm -f $(B)/tests/SODOSPAR.pdb

$(B)/tests/FSTEST.EXE: tests/fstest.c | $(B)/tests
	$(ZIG) cc -target x86_64-windows-gnu -O2 $< -o $@
	rm -f $(B)/tests/FSTEST.pdb

$(B)/tests/BIGWRITE.EXE: tests/bigwrite.c | $(B)/tests
	$(ZIG) cc -target x86_64-windows-gnu -O2 $< -o $@
	rm -f $(B)/tests/BIGWRITE.pdb

# hora e fuso (SET FUSO, k32.c): D:\TZTEST.EXE termina com TZTEST OK
$(B)/tests/TZTEST.EXE: tests/tztest.c | $(B)/tests
	$(ZIG) cc -target x86_64-windows-gnu -O2 $< -o $@
	rm -f $(B)/tests/TZTEST.pdb
