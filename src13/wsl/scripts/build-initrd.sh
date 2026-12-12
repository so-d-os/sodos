#!/bin/sh
# build-initrd.sh - INITRD.IMG e VMLINUZ do WSL do SODOS (disco persistente).
#
# O INITRD.IMG (wsl/scripts/imagem/init) sobe o Debian do disco persistente
# de D:\APPS\VM ("WSL novo" no SODOS) e, com o disco vazio, instala antes: a
# imagem publica do Docker Hub (padrao rust:1-trixie) camada por camada, o
# resto pelo apt e o Rust nightly. Nada do Debian vai na release: so este
# initrd (~3 MB), o kernel e o WSL.EXE.
#
#   sh wsl/scripts/build-initrd.sh          -> wsl/build/image/INITRD.IMG, VMLINUZ
#   IMAGEM=rust:1-trixie                    imagem base (o digest do manifesto de hoje
#                                           fica fixo no initrd: o instalador confere)
#   KIMG=".../kernel"                       kernel (padrao: o do WSL2 deste Windows)
#   PACOTES="..."                           o que o apt poe por cima
# Precisa de curl, openssl, ca-certificates, cpio e do busybox estatico
# (apt-get download busybox-static, como o make-testdisk.sh).
set -e
S=$(cd "$(dirname "$0")/.." && pwd)
OUT=${OUT:-$S/build/image}
T=$HOME/wsltools
W=$T/initrd-work
IMAGEM=${IMAGEM:-rust:1-trixie}
KIMG=${KIMG:-"/mnt/c/Program Files/WSL/tools/kernel"}
# Compilar o SODOS na VM (kernel, c_compiler, DLLs, WSL.EXE), o WINE.DLL e o
# Firefox (src13/firefox/docs/05-firefox-build.md). A rust:1-trixie ja traz
# gcc 14, make, git, curl, wget, python3 e o Rust estavel.
PACOTES=${PACOTES:-"bash-completion iproute2 iputils-ping kmod less nano ca-certificates curl wget git \
openssh-client python3 python3-venv file xz-utils unzip zip zstd util-linux procps make nasm e2fsprogs \
dosfstools mtools xxd cpio pkg-config m4 bison flex patch rsync g++ gcc-multilib clang lld llvm \
libclang-dev nodejs npm cbindgen cmake meson ninja-build"}

# busybox estatico (o do make-testdisk.sh ou o do build-image.sh)
BB=
for b in "$T/root/usr/bin/busybox" "$T/bb/bin/busybox" "$T/bb/usr/bin/busybox"; do
  [ -x "$b" ] && BB=$b && break
done
if [ -z "$BB" ]; then
  mkdir -p "$T/deb" && (cd "$T/deb" && apt-get download busybox-static) &&
    dpkg-deb -x "$T"/deb/busybox-static_*.deb "$T/root"
  BB=$T/root/usr/bin/busybox
fi
"$BB" --list | grep -qx ssl_client || { echo "build-initrd: o busybox nao tem https (ssl_client)"; exit 1; }
[ -f "$KIMG" ] || { echo "build-initrd: kernel nao achado: $KIMG (KIMG=...)"; exit 1; }

# digest do manifesto da imagem, hoje: o instalador baixa por ele e confere a
# cadeia toda (manifesto -> camadas pelo sha256), alem do certificado
case "$IMAGEM" in
  *@sha256:*) REF=$IMAGEM ;;
  *)
    R=${IMAGEM%%:*}
    TAG=${IMAGEM#*:}
    case "$R" in */*) ;; *) R=library/$R ;; esac
    TOK=$(curl -fsS "https://auth.docker.io/token?service=registry.docker.io&scope=repository:$R:pull" |
      sed 's/.*"token":"\([^"]*\)".*/\1/')
    ACC="Accept: application/vnd.oci.image.index.v1+json, application/vnd.docker.distribution.manifest.list.v2+json, application/vnd.docker.distribution.manifest.v2+json, application/vnd.oci.image.manifest.v1+json"
    D=$(curl -fsS -H "Authorization: Bearer $TOK" -H "$ACC" "https://registry-1.docker.io/v2/$R/manifests/$TAG" |
      sha256sum | cut -d' ' -f1)
    [ ${#D} = 64 ] || { echo "build-initrd: nao resolvi o digest de $IMAGEM"; exit 1; }
    REF=$IMAGEM@sha256:$D
    ;;
esac
echo "build-initrd: imagem $REF"

rm -rf "$W" && mkdir -p "$W/bin" "$W/dev" "$W/proc" "$W/sys" "$W/root" "$W/etc/sodos" "$W/sodos" \
  "$W/usr/local/sbin" "$W/lib/modules"
cp "$BB" "$W/bin/busybox"
cp "$S/scripts/imagem/init" "$W/init"
cp "$S/scripts/imagem/sodos-init" "$S/scripts/imagem/sodos-agent" "$W/sodos/"
chmod 755 "$W/init" "$W/sodos/"*
echo "$REF" > "$W/etc/sodos/imagem"
echo "$PACOTES" | tr -s ' \n' '  ' > "$W/etc/sodos/pacotes"
echo >> "$W/etc/sodos/pacotes"
# mke2fs de verdade (o do busybox so faz ext2) e o openssl, com as bibliotecas.
# O https do wget do busybox vai pelo "openssl s_client" quando ele existe, e
# confere o certificado (CAs abaixo); o TLS interno do busybox falha com o
# Docker Hub e a Cloudflare ("bad MAC").
MK=$(command -v mke2fs || echo /sbin/mke2fs)
OS=$(command -v openssl) || { echo "build-initrd: falta o openssl"; exit 1; }
CA=/etc/ssl/certs/ca-certificates.crt
[ -f "$CA" ] || { echo "build-initrd: falta $CA (ca-certificates)"; exit 1; }
cp "$MK" "$W/usr/local/sbin/mke2fs"
mkdir -p "$W/usr/bin" "$W/etc/ssl/certs" "$W/usr/lib/ssl"
cp "$OS" "$W/usr/bin/openssl"
cp -L "$CA" "$W/etc/ssl/certs/"
ln -s /etc/ssl/certs/ca-certificates.crt "$W/usr/lib/ssl/cert.pem"
ln -s /etc/ssl/certs "$W/usr/lib/ssl/certs"
[ -f /etc/mke2fs.conf ] && cp /etc/mke2fs.conf "$W/etc/"
for l in $( (ldd "$MK"; ldd "$OS") | awk '/=>/ {print $3}' | sort -u); do
  mkdir -p "$W$(dirname "$l")"
  cp -L "$l" "$W$l"
done
# o ld-linux pelo caminho que o binario pede
mkdir -p "$W/lib64"
cp -L /lib64/ld-linux-x86-64.so.2 "$W/lib64/"
CPIO=$(command -v cpio || echo "$T/cp/usr/bin/cpio")
mkdir -p "$OUT"
(cd "$W" && find . | "$CPIO" -o -H newc -R 0:0 2>/dev/null | gzip -9) > "$OUT/INITRD.IMG"
rm -f "$OUT/VMLINUZ"
cp "$KIMG" "$OUT/VMLINUZ"
ls -l "$OUT/INITRD.IMG" "$OUT/VMLINUZ"
