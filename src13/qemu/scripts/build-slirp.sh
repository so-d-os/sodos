#!/bin/sh
# build-slirp.sh - libslirp 4.8 estatica (LP64/SOX2) em sodos/sysroot.
# E a rede "-netdev user" do QEMU: NAT dentro do processo, com DHCP e DNS
# proprios (10.0.2.x), sobre os soquetes TCP do kernel do SODOS
# (firefox/sodos/port/sodos_sock.c). O kernel nao tem UDP: o sodos_sock.c
# responde as perguntas de DNS (porta 53) com o k_dns, e o resto do UDP volta
# ENETUNREACH (o convidado recebe ICMP de destino inalcancavel).
# Depois: configure-qemu.sh --enable-slirp (o configure acha o slirp.pc).
set -e
S=$(cd "$(dirname "$0")/.." && pwd)
. "$S/scripts/env.sh"
V=4.8.0
L=$(sh "$S/scripts/fetch-src.sh" "https://gitlab.freedesktop.org/slirp/libslirp/-/archive/v$V/libslirp-v$V.tar.gz" | tail -1)
B=$BUILD_ROOT/libslirp-$V
if [ ! -f "$B/build.ninja" ]; then
  rm -rf "$B"
  "$MESON" setup "$B" "$L" \
    --cross-file "$S/sodos/meson-cross.ini" --cross-file "$S/sodos/cross-sodos.ini" \
    --buildtype=release -Ddefault_library=static
fi
ninja -C "$B" libslirp.a "$@"

# Instala no sysroot: .a, headers (include/slirp) e slirp.pc.
I=$SYSROOT/include/slirp
rm -rf "$I"
mkdir -p "$I"
cp "$B/libslirp.a" "$SYSROOT/lib/"
cp "$L/src/libslirp.h" "$B/libslirp-version.h" "$I/"
cat > "$SYSROOT/lib/pkgconfig/slirp.pc" <<PC
prefix=$SYSROOT
libdir=\${prefix}/lib
includedir=\${prefix}/include

Name: slirp
Description: User-space network stack (SODOS LP64, estatica)
Version: $V
Requires: glib-2.0
Libs: -L\${libdir} -lslirp
Cflags: -I\${includedir}/slirp
PC
echo "ok: libslirp $V em $SYSROOT"
