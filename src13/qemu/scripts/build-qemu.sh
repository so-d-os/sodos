#!/bin/sh
# build-qemu.sh - compila o QEMU ja configurado (scripts/configure-qemu.sh).
#   sh scripts/build-qemu.sh          # so o qemu-system-i386 (os testes de fp nao linkam)
#   sh scripts/build-qemu.sh -k 0     # segue apos erros (para medir o que falta)
set -e
S=$(cd "$(dirname "$0")/.." && pwd)
. "$S/scripts/env.sh"
V=${QEMU_VERSION:-9.2.0}
T=${QEMU_TARGET:-i386}
if [ "$T" = i386 ]; then B=${QEMU_BUILD_DIR:-$BUILD_ROOT/qemu-$V}; else B=${QEMU_BUILD_DIR:-$BUILD_ROOT/qemu-$V-$T}; fi
[ $# -gt 0 ] || set -- qemu-system-$T
ninja -C "$B" "$@"
