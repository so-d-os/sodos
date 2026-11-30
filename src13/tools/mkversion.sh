#!/bin/sh
# mkversion.sh - gera kernel/version.h (VER, banner antes do prompt,
# Gerenciador, TROCA e \LOG\BOOT.LOG mostram esta string).
#
# O numero de build e sequencial e fica em kernel/BUILD (vai para o git): e o
# numero do ultimo kernel compilado. Cada kernel novo soma 1, aqui (make, na
# VM) ou no KBUILD.BAT do SODOS (develop/kbuild/BUILDNUM.EXE, mesma regra).
# Nao depende do git nem de rede. O commit entra na string so como
# informacao, com '+' quando ha mudancas nao commitadas em src13.
#
#   sh tools/mkversion.sh            regrava com o numero atual (make version)
#   sh tools/mkversion.sh --commit   so se falta o version.h (o Makefile roda
#                                    a cada make, antes de compilar)
#   sh tools/mkversion.sh --kernel   kernel.elf sendo religado: soma 1
cd "$(dirname "$0")/.." || exit 1
modo=${1:-}
H=kernel/version.h
B=kernel/BUILD

if [ "$modo" = --commit ] && [ -f "$H" ]; then exit 0; fi

n=$(tr -d ' \r\n' < "$B" 2>/dev/null)
case "$n" in '' | *[!0-9]*) n=0 ;; esac
if [ "$modo" = --kernel ]; then
  n=$((n + 1))
  printf '%s\n' "$n" > "$B"
fi

sha=$(git rev-parse HEAD 2>/dev/null)
[ -n "$sha" ] || sha=semgit
git_rev=$(git rev-parse --short HEAD 2>/dev/null || echo semgit)
# --ignore-cr-at-eol: o git do WSL num checkout do Windows ve CRLF em tudo;
# --diff-filter=t: o GIT.EXE grava os symlinks como arquivo comum
# (typechange), e isso nao e mudanca de codigo. O BUILD nao conta.
if [ "$sha" != semgit ] &&
  ! git diff --quiet --ignore-cr-at-eol --diff-filter=t HEAD -- . ":(exclude)$B" 2>/dev/null; then
  git_rev="${git_rev}+"
fi

ver=$(tr -d ' \r\n' < kernel/VERSION 2>/dev/null)
[ -n "$ver" ] || ver=1.0
when=$(date '+%Y-%m-%d %H:%M')
cat > "$H" <<EOH
/* Gerado por tools/mkversion.sh - nao editar. */
#ifndef SODOS_VERSION_H
#define SODOS_VERSION_H
#define SODOS_VER_NUMBER "$ver"
#define SODOS_VER_BUILD $n
#define SODOS_VER_LOCAL 0
#define SODOS_VER_DATE "$when"
#define SODOS_VER_GIT "$git_rev"
#define SODOS_VER_COMMIT "$sha"
#define SODOS_VERSION "SODOS $ver build $n ($when, $git_rev)"
#endif
EOH
echo "versao: SODOS $ver build $n ($when, $git_rev)"
