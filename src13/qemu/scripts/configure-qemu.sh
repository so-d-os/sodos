#!/bin/sh
# configure-qemu.sh - configura o QEMU para o alvo x86_64-sodos (LP64/SOX2)
# com o toolchain do port do Firefox e as libs de sodos/sysroot (glib, zlib).
#
#   sh scripts/configure-qemu.sh            # i386-softmmu, minimo
#   sh scripts/configure-qemu.sh --foo=bar  # opcoes extras repassadas ao configure
set -e
S=$(cd "$(dirname "$0")/.." && pwd)
. "$S/scripts/env.sh"
V=${QEMU_VERSION:-9.2.0}
Q=$S/vendor/qemu-$V
# QEMU_TARGET=x86_64: qemu-system-x86_64 (o kernel do SODOS e 64 bits); o
# padrao continua i386 (FreeDOS, Tiny Core). Cada alvo tem o seu build.
T=${QEMU_TARGET:-i386}
# Build no ext4 do WSL: no /mnt/c o meson acusa clock skew e o ninja e lento.
if [ "$T" = i386 ]; then B=${QEMU_BUILD_DIR:-$BUILD_ROOT/qemu-$V}; else B=${QEMU_BUILD_DIR:-$BUILD_ROOT/qemu-$V-$T}; fi

[ -d "$Q" ] || { echo "falta $Q; rode setup.sh"; exit 1; }
[ -x "$TOOLS/venv/bin/python" ] || { echo "falta o venv; rode setup.sh"; exit 1; }

export PKG_CONFIG=x86_64-sodos-pkg-config
export QEMU_EXTRA_MACHINE_FILE="$S/sodos/cross-sodos.ini"
# Dispositivos: sodos/devices/<alvo>-sodos.mak (o QEMU so procura em configs/).
cp "$S/sodos/devices/$T-sodos.mak" "$Q/configs/devices/$T-softmmu/sodos.mak"
# Tela de texto no console do SODOS (-display curses): patches/0003 liga no build.
cp "$S/sodos/ui/sodos.c" "$Q/ui/sodos.c"
# Acelerador AMD-V (-accel sodosvm) e o emulador x86 do QEMU 11.1 que ele usa
# para MMIO: patches/0004 liga os dois no build (so no x86_64).
mkdir -p "$Q/target/i386/sodosvm" "$Q/target/i386/emulate"
cp "$S"/sodos/accel/* "$Q/target/i386/sodosvm/"
cp "$S"/sodos/emulate/* "$Q/target/i386/emulate/"
mkdir -p "$B"
cd "$B"
# ucontext: sodos_ucontext.c; o backend sigaltstack precisaria de sinais.
"$Q/configure" \
  --python="$TOOLS/venv/bin/python" \
  --cc=x86_64-sodos-gcc64 \
  --cxx=x86_64-sodos-g++64 \
  --host-cc=gcc \
  --cross-prefix= \
  --objcc=false \
  --target-list=$T-softmmu \
  --without-default-features \
  --without-default-devices \
  --disable-docs \
  --disable-tools \
  --disable-guest-agent \
  --disable-werror \
  --enable-tcg \
  --enable-vmdk \
  --disable-install-blobs \
  --with-coroutine=ucontext \
  --with-devices-$T=sodos \
  --extra-cflags="-I$SYSROOT/include -idirafter $SYSROOT/include-uapi" \
  "$@" > "$S/build/configure.log" 2>&1 || { tail -15 "$S/build/configure.log"; exit 1; }
tail -3 "$S/build/configure.log"
