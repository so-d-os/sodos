#!/bin/sh
# build-image.sh - Linux proprio do WSL do SODOS (sem Windows/NTFS).
#
# Gera em wsl/build/image/ (copiar para D:\WSL\ do SODOS):
#   DEBIAN.IMG  ext4 com Debian 12 minimo (bash, git, curl, python3...) e os
#               modulos de rede/9p do kernel abaixo
#   VMLINUZ     kernel (o deste Linux, /boot; virtio_pci embutido)
#   INITRD.IMG  initrd pequeno: busybox + virtio_blk, monta /dev/vda e passa
#               para o /sbin/sodos-init da imagem
#
# Tudo sem root. Sem newuidmap (pacote uidmap, setuid) o mmdebstrap nao roda
# em --mode=unshare, e o fakechroot nao acha o chroot; entao:
#   1. mmdebstrap --mode=chrootless --variant=extract dentro do fakeroot: so
#      desempacota (dono 0 no tar) e o --extract-hook guarda os .deb em
#      /sodos-debs;
#   2. mke2fs -d dentro de "unshare -r" (dono 0 na imagem);
#   3. um boot no QEMU deste PC (root de verdade na VM) roda o dpkg -i dos
#      .deb (scripts dos pacotes, base de dados do dpkg), cria o /etc/passwd
#      e apaga /sodos-debs. Mesmo kernel e initrd que o WSL.EXE usa.
# mmdebstrap, busybox-static e fakeroot vem de "apt-get download" em ~/wsltools.
#
#   sh wsl/scripts/build-image.sh            (MB=2000 tamanho da imagem)
#   KVER=6.10.7-policorp-amd64 sh ...        (outro kernel de /boot)
#   KIMG="/mnt/c/Program Files/WSL/tools/kernel" sh ...
#                                            (bzImage fora do /boot; o WSL2
#                                            nao tem /boot, so /lib/modules)
#   FRESH=1 sh ...                         (baixa os pacotes de novo)
#   PARTS=0 sh ...                           (um DEBIAN.IMG so, MB < 2048)
# Saida em partes DEBIAN.000, .001... de 128 MB (o WSL.EXE novo le assim; o
# k_fsize do SODOS e int, entao um arquivo so fica abaixo de 2 GB). Com partes
# o MB pode passar de 2048. A imagem ja vem com gcc 12, binutils, libc6-dev,
# make, nasm e e2fsprogs (compilar o SODOS na VM, sem o FERRAM.SH).
# Para so acrescentar pacotes a imagem atual, sem este PC: nova-imagem.sh.
set -e
S=$(cd "$(dirname "$0")/.." && pwd)
OUT=${OUT:-$S/build/image}
W=${WORK:-$HOME/wsltools/image-work}
T=$HOME/wsltools
KVER=${KVER:-$(uname -r)}
MB=${MB:-6144}
PARTS=${PARTS:-1}
[ "$PARTS" = 1 ] || [ "$MB" -lt 2048 ] || { echo "PARTS=0 pede MB < 2048 (k_fsize do SODOS e int)"; exit 1; }
# Debian 13: o gcc 14 (a libc++ 18 do Firefox pede gcc >= 13), clang 19, Node 20
SUITE=${SUITE:-trixie}
MIRROR=${MIRROR:-http://deb.debian.org/debian}
PKGS=bash,bash-completion,coreutils,procps,iproute2,iputils-ping,kmod,less,nano,ca-certificates,curl,wget,git
PKGS=$PKGS,openssh-client,python3,file,xz-utils,unzip,util-linux,dpkg,apt,base-files,base-passwd,debianutils
PKGS=$PKGS,init-system-helpers,login,passwd,sed,grep,tar,gzip,findutils,diffutils,hostname,ncurses-base
PKGS=$PKGS,ncurses-bin,perl-base,mawk,dash,usrmerge,libc-bin,sysvinit-utils,mount
# compilar o SODOS na VM (kernel, c_compiler, DLLs, WSL.EXE)
PKGS=$PKGS,gcc,cpp,binutils,libc6-dev,make,nasm,e2fsprogs
# FERRAMENTAS=1 (padrao): compilar na VM tambem o kernel, o c_compiler, o
# WINE.DLL e o Firefox do SODOS (src13/firefox/docs/05-firefox-build.md):
# g++, multilib, mtools, clang/lld/libclang, Node, cbindgen, cmake/meson/ninja
# e o Rust nightly com rust-src em /opt/rust (rustup; /etc/profile.d/rust.sh).
FERRAMENTAS=${FERRAMENTAS:-1}
if [ "$FERRAMENTAS" = 1 ]; then
  PKGS=$PKGS,g++,gcc-multilib,mtools,dosfstools,xxd,cpio,python3-venv,pkg-config,m4,bison,flex,patch
  PKGS=$PKGS,zip,zstd,rsync,clang,lld,llvm,libclang-dev,nodejs,npm,cbindgen,cmake,meson,ninja-build
fi

mkdir -p "$OUT" "$W" "$T/debs"
if [ ! -x "$T/mm/usr/bin/mmdebstrap" ] || { [ ! -x "$T/bb/bin/busybox" ] && [ ! -x "$T/bb/usr/bin/busybox" ]; } || [ ! -x "$T/fk/usr/bin/faked-sysv" ]; then
  (cd "$T/debs" && apt-get download mmdebstrap busybox-static fakeroot libfakeroot)
  mkdir -p "$T/mm" "$T/bb" "$T/fk"
  dpkg -x "$T"/debs/mmdebstrap_*.deb "$T/mm"
  dpkg -x "$T"/debs/busybox-static_*.deb "$T/bb"
  dpkg -x "$T"/debs/fakeroot_*.deb "$T/fk"
  dpkg -x "$T"/debs/libfakeroot_*.deb "$T/fk"
fi
BB=$T/bb/bin/busybox
[ -x "$BB" ] || BB=$T/bb/usr/bin/busybox
# cpio (initrd): o WSL2 nao tem; vem de "apt-get download cpio" em ~/wsltools/cp
if ! command -v cpio > /dev/null; then
  if [ ! -x "$T/cp/usr/bin/cpio" ]; then
    (cd "$T/debs" && apt-get download cpio) && dpkg -x "$T"/debs/cpio_*.deb "$T/cp"
  fi
  PATH=$T/cp/usr/bin:$PATH
fi
M=/lib/modules/$KVER
KIMG=${KIMG:-/boot/vmlinuz-$KVER}
[ -f "$KIMG" ] && [ -d "$M" ] || { echo "kernel $KVER nao achado ($KIMG e $M); KIMG= aponta o bzImage"; exit 1; }

# 0. Rust nightly (FERRAMENTAS=1): rustup-init com RUSTUP_HOME/CARGO_HOME em
# ~/wsltools/rust; os binarios do rustup acham a pasta pelas variaveis, entao
# a arvore vai inteira para /opt/rust da imagem.
if [ "$FERRAMENTAS" = 1 ] && [ ! -x "$T/rust/cargo/bin/rustc" ]; then
  mkdir -p "$T/rust"
  curl -sSf -o "$T/rustup-init" https://static.rust-lang.org/rustup/dist/x86_64-unknown-linux-gnu/rustup-init
  chmod +x "$T/rustup-init"
  RUSTUP_HOME=$T/rust/rustup CARGO_HOME=$T/rust/cargo "$T/rustup-init" -y -q --no-modify-path \
    --profile minimal --default-toolchain nightly -c rust-src
fi

# 1. Debian minimo (tar so desempacotado + os .deb em /sodos-debs)
[ -n "$FRESH" ] && rm -f "$W/rootfs.tar"
# chave do Debian: num Ubuntu (WSL2) o apt so tem as do Ubuntu e o mmdebstrap
# para em "NO_PUBKEY"; o pacote debian-archive-keyring fica em ~/wsltools/kr
KR=$T/kr/usr/share/keyrings/debian-archive-keyring.gpg
if [ ! -f /usr/share/keyrings/debian-archive-keyring.gpg ] && [ ! -f "$KR" ]; then
  (cd "$T/debs" && apt-get download debian-archive-keyring) && dpkg -x "$T"/debs/debian-archive-keyring_*.deb "$T/kr"
fi
KEYOPT=
[ -f /usr/share/keyrings/debian-archive-keyring.gpg ] || KEYOPT=--keyring=$KR
if [ ! -s "$W/rootfs.tar" ]; then
  PATH="$T/fk/usr/bin:$T/mm/usr/bin:/usr/sbin:/sbin:$PATH" \
    "$T/fk/usr/bin/fakeroot-sysv" -l "$T/fk/usr/lib/x86_64-linux-gnu/libfakeroot/libfakeroot-sysv.so" \
    -f "$T/fk/usr/bin/faked-sysv" -- \
    mmdebstrap --mode=chrootless --variant=extract $KEYOPT --include="$PKGS" \
    --extract-hook='mkdir -p "$1/sodos-debs"; cp "$1"/var/cache/apt/archives/*.deb "$1/sodos-debs/"' \
    "$SUITE" "$W/rootfs.tar" "$MIRROR" > "$W/mmdebstrap.log" 2>&1 || { tail "$W/mmdebstrap.log"; exit 1; }
fi

# 2. scripts da imagem
# sodos-init e sodos-agent: wsl/scripts/imagem/ (o INITRD.IMG instalador usa os mesmos)
cp "$S/scripts/imagem/sodos-init" "$W/sodos-init"
cp "$S/scripts/imagem/sodos-agent" "$W/sodos-agent"

cat > "$W/sodos-setup" <<'SETUP'
#!/bin/sh
# primeiro boot (QEMU do PC que gerou a imagem): instala os pacotes de verdade
PATH=/usr/sbin:/usr/bin:/sbin:/bin
export PATH DEBIAN_FRONTEND=noninteractive
mount -t proc proc /proc; mount -t sysfs sys /sys; mount -t devtmpfs dev /dev 2>/dev/null
mkdir -p /dev/pts /run /tmp; mount -t devpts devpts /dev/pts; mount -t tmpfs tmpfs /run
echo "sodos-setup: dpkg -i $(ls /sodos-debs | wc -l) pacotes"
dpkg --install --force-depends --force-confnew /sodos-debs/*.deb > /root/setup.log 2>&1
dpkg --configure -a --force-depends >> /root/setup.log 2>&1
dpkg --configure -a >> /root/setup.log 2>&1
echo "sodos-setup: dpkg rc=$? instalados: $(dpkg -l | grep -c '^ii')"
[ -s /etc/passwd ] || cp /usr/share/base-passwd/passwd.master /etc/passwd
[ -s /etc/group ] || cp /usr/share/base-passwd/group.master /etc/group
passwd -d root >/dev/null 2>&1
update-ca-certificates >/dev/null 2>&1
rm -rf /sodos-debs /var/cache/apt/archives/*.deb
echo "sodos-setup: $(bash --version | head -1)"
echo "sodos-setup: $(git --version)"
echo SODOS-SETUP-OK
sync
/usr/local/bin/busybox poweroff -f
echo o > /proc/sysrq-trigger
sleep 10
SETUP

# initrd: busybox + virtio_blk
rm -rf "$W/initrd" && mkdir -p "$W/initrd/bin" "$W/initrd/dev" "$W/initrd/proc" "$W/initrd/sys" "$W/initrd/root" "$W/initrd/lib/modules"
cp "$BB" "$W/initrd/bin/busybox"
# (o kernel do WSL2 tem o virtio_blk embutido: sem o .ko, o insmod so falha)
cp "$M/kernel/drivers/block/virtio_blk.ko" "$W/initrd/lib/modules/" 2>/dev/null || true
cat > "$W/initrd/init" <<'RD'
#!/bin/busybox sh
# initrd do WSL do SODOS: carrega o virtio_blk, monta /dev/vda e passa para o
# init da imagem (init= da linha do kernel; padrao /sbin/sodos-init).
B=/bin/busybox
$B mount -t proc proc /proc
$B mount -t sysfs sys /sys
$B mount -t devtmpfs dev /dev
$B insmod /lib/modules/virtio_blk.ko
init=/sbin/sodos-init
for a in $($B cat /proc/cmdline); do
  case "$a" in init=*) init=${a#init=} ;; esac
done
n=0
while [ ! -b /dev/vda ] && [ $n -lt 50 ]; do $B sleep 0.1; n=$((n + 1)); done
if ! $B mount -t ext4 -o rw /dev/vda /root; then
  echo "initrd: nao montei /dev/vda"
  exec $B sh
fi
$B umount /sys /proc
$B mount --move /dev /root/dev 2>/dev/null || $B umount /dev
exec $B switch_root /root "$init" "$@"
RD
chmod 755 "$W/initrd/init"
(cd "$W/initrd" && find . | cpio -o -H newc 2>/dev/null | gzip -9) > "$OUT/INITRD.IMG"
rm -f "$OUT/VMLINUZ" # o do /mnt/c vem sem permissao de escrita
cp "$KIMG" "$OUT/VMLINUZ"

# 3. ext4: extrai, acrescenta e grava como "root" num namespace
rm -f "$OUT/DEBIAN.IMG"
cp "$BB" "$OUT/../busybox.tmp"
unshare -r sh -e -c '
W=$1; M=$2; KVER=$3; OUT=$4; MB=$5; T=$6; SUITE=$7
rm -rf "$W/root"; mkdir -p "$W/root"
tar -xf "$W/rootfs.tar" -C "$W/root" --no-same-owner --exclude="./dev/*" 2>/dev/null || true
install -m 755 "$W/sodos-init" "$W/root/sbin/sodos-init"
install -m 755 "$W/sodos-setup" "$W/root/sbin/sodos-setup"
install -D -m 755 "$W/sodos-agent" "$W/root/usr/local/sbin/sodos-agent"
install -D -m 755 "$4/../busybox.tmp" "$W/root/usr/local/bin/busybox"
echo sodos-wsl > "$W/root/etc/hostname"
if [ -x "$T/rust/cargo/bin/rustc" ]; then
  mkdir -p "$W/root/opt" && cp -a "$T/rust" "$W/root/opt/rust"
  mkdir -p "$W/root/etc/profile.d"
  printf "export RUSTUP_HOME=/opt/rust/rustup CARGO_HOME=/opt/rust/cargo\nexport PATH=/opt/rust/cargo/bin:\$PATH\n" > "$W/root/etc/profile.d/rust.sh"
fi
printf "SODOS-Debian (%s) gerada em %s por src13/wsl/scripts/build-image.sh\n" "$SUITE" "$(date +%Y-%m-%d)" > "$W/root/etc/sodos-imagem"
printf "/dev/vda / ext4 rw 0 1\n" > "$W/root/etc/fstab"
mkdir -p "$W/root/lib/modules/$KVER"
for f in kernel/drivers/block/virtio_blk.ko kernel/drivers/net/virtio_net.ko kernel/drivers/net/net_failover.ko \
         kernel/net/core/failover.ko kernel/lib/dim/dimlib.ko kernel/fs/9p/9p.ko kernel/net/9p/9pnet.ko \
         kernel/net/9p/9pnet_virtio.ko kernel/fs/netfs/netfs.ko kernel/drivers/char/virtio_console.ko; do
  [ -f "$M/$f" ] || continue # kernel do WSL2: virtio e 9p embutidos
  mkdir -p "$W/root/lib/modules/$KVER/$(dirname $f)"
  cp "$M/$f" "$W/root/lib/modules/$KVER/$f"
done
cp "$M/modules.order" "$M/modules.builtin" "$M/modules.builtin.modinfo" "$W/root/lib/modules/$KVER/" 2>/dev/null || true
/sbin/depmod -b "$W/root" "$KVER"
/usr/sbin/mke2fs -q -t ext4 -L SODOSWSL -d "$W/root" "$OUT/DEBIAN.IMG" "${MB}M"
' sh "$W" "$M" "$KVER" "$OUT" "$MB" "$T" "$SUITE"
rm -f "$OUT/../busybox.tmp"

# 4. primeiro boot no QEMU: dpkg de verdade (root na VM)
timeout 3600 qemu-system-x86_64 -accel kvm -cpu host -smp 4 -m 4096 -nographic -no-reboot \
  -kernel "$OUT/VMLINUZ" -initrd "$OUT/INITRD.IMG" \
  -append "console=ttyS0 root=/dev/vda rw init=/sbin/sodos-setup panic=-1" \
  -drive file="$OUT/DEBIAN.IMG",format=raw,if=virtio > "$W/setup.log" 2>&1 < /dev/null || true
grep -a "sodos-setup\|SODOS-SETUP-OK\|Kernel panic\|initrd:" "$W/setup.log" | tail -8
grep -aq SODOS-SETUP-OK "$W/setup.log" || { echo "build-image: o primeiro boot falhou (ver $W/setup.log)"; exit 1; }
# Encolhe para o usado + FREE_MB (padrao 1024): o livre do ext4 so vira
# download, e o que a VM grava vai para a camada em RAM (-w do WSL.EXE).
FREE_MB=${FREE_MB:-1024}
if [ "$FREE_MB" -gt 0 ]; then
  PATH=$PATH:/sbin:/usr/sbin
  e2fsck -fy "$OUT/DEBIAN.IMG" >/dev/null 2>&1 || true
  resize2fs -M "$OUT/DEBIAN.IMG" >/dev/null 2>&1
  bs=$(dumpe2fs -h "$OUT/DEBIAN.IMG" 2>/dev/null | awk '/^Block size:/{print $3}')
  bc=$(dumpe2fs -h "$OUT/DEBIAN.IMG" 2>/dev/null | awk '/^Block count:/{print $3}')
  mb=$(( (bc * bs >> 20) + FREE_MB ))
  mb=$(( (mb + 1) / 2 * 2 )) # multiplo de 2 MB (IMG_CHUNK do WSL.EXE)
  resize2fs "$OUT/DEBIAN.IMG" "${mb}M" >/dev/null 2>&1
  truncate -s "${mb}M" "$OUT/DEBIAN.IMG"
  e2fsck -fn "$OUT/DEBIAN.IMG" >/dev/null 2>&1 || { echo "build-image: o ext4 nao passou no e2fsck depois de encolher"; exit 1; }
  echo "build-image: imagem com $mb MB ($FREE_MB MB livres)"
fi
if [ "$PARTS" = 1 ]; then
  rm -f "$OUT"/DEBIAN.[0-9][0-9][0-9]
  split -b 128M -d -a 3 "$OUT/DEBIAN.IMG" "$OUT/DEBIAN."
  rm -f "$OUT/DEBIAN.IMG"
fi
ls -la "$OUT"
