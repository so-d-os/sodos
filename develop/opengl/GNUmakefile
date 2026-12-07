# OpenGL do SODOS: demos e jogos. Roda na VM (Bash do Claude ou WSL).
# O trabalho fica no build.sh; aqui so os alvos.
#   make            demos e jogos na versao rapida (gcc -mx32, GLX.LIB)
#   make demos      demos/*X.EXE
#   make jogos      jogos/*/NOME.EXE
#   make cosmic     um jogo so (qualquer pasta de jogos/)
#   make lento      GL.LIB pelo cc do SODOS + demos/*.EXE (lenta)
#   make install    GL.LIB e os .H em D:\GL
#   make clean      apaga /tmp/gl e os EXE/LIB gerados
#   make tinygl     clona o TinyGL e aplica sodos/tinygl.patch
SH    = sh build.sh
JOGOS = $(notdir $(patsubst %/,%,$(wildcard jogos/*/)))

.PHONY: all demos jogos lento install clean tinygl $(JOGOS)

all: demos jogos

tinygl/src/zgl.h:
	git clone --depth 1 https://github.com/C-Chads/tinygl.git tinygl
	cd tinygl && git apply ../sodos/tinygl.patch

tinygl: tinygl/src/zgl.h

demos: tinygl/src/zgl.h
	$(SH) x

jogos: $(JOGOS)

$(JOGOS): tinygl/src/zgl.h
	$(SH) jogo $@

lento: tinygl/src/zgl.h
	$(SH)

install: tinygl/src/zgl.h
	$(SH) install

clean:
	rm -rf /tmp/gl
	rm -f GL.LIB GLX.LIB demos/*.EXE jogos/*/*.EXE
