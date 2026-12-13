#!/bin/sh
# Prepara o WSL (Ubuntu/Debian) para compilar e rodar o SODOS no QEMU.
# Roda como root:  wsl -u root sh tools/wsl-setup.sh <usuario>
# (o setup-wsl.bat faz isso). Depois: wsl --shutdown, para o grupo kvm valer.
set -e
U=${1:-${SUDO_USER:-}}
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq build-essential gcc-multilib nasm make \
  qemu-system-x86 qemu-utils mtools dosfstools fdisk gdb xxd python3
# KVM no WSL2: /dev/kvm e do grupo kvm. Sem ele o Makefile cai para TCG (lento).
if [ -n "$U" ] && [ "$U" != root ]; then usermod -aG kvm "$U"; fi
echo "WSL pronto. Rode: wsl --shutdown  e depois run.bat"
