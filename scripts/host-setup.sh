#!/usr/bin/env bash
# One-time setup of the Ubuntu 22.04 (WSL2) build host for Orbitrace.
# Run inside Ubuntu:  bash scripts/host-setup.sh
set -euo pipefail

echo "== Installing host packages (QEMU, build tools, Python) =="
sudo apt-get update
sudo apt-get install -y qemu-system-x86 qemu-utils cmake make build-essential \
    python3 python3-venv python3-pip openssh-client rsync \
    net-tools bridge-utils libvirt-clients libvirt-daemon-system \
    libgtk-3-0 libxtst6 libnss3 libasound2

echo "== QEMU networking: libvirt's virbr0 bridge with DHCP (what mkqnximage expects) =="
# WSL needs systemd for libvirtd: /etc/wsl.conf -> [boot] systemd=true (Ubuntu 22.04 WSL default).
sudo systemctl enable --now libvirtd || true
sudo virsh net-autostart default || true
sudo virsh net-start default 2>/dev/null || true
sudo mkdir -p /etc/qemu
grep -qs '^allow virbr0' /etc/qemu/bridge.conf || echo 'allow virbr0' | sudo tee -a /etc/qemu/bridge.conf
sudo chown root:root /usr/lib/qemu/qemu-bridge-helper
sudo chmod u+s /usr/lib/qemu/qemu-bridge-helper

echo "== Checking hardware acceleration =="
if [ -e /dev/kvm ]; then
    echo "OK: /dev/kvm present (QEMU will use KVM)"
    if ! groups | grep -qw kvm; then
        sudo usermod -aG kvm "$USER"
        echo "Added $USER to the kvm group: run 'wsl --shutdown' in Windows, then reopen Ubuntu."
    fi
else
    echo "WARNING: /dev/kvm missing. QEMU will run without KVM (slow, noisier timing)."
    echo "Enable nested virtualization for WSL2 (see docs/SETUP.md, step 2)."
fi

echo "== SSH key for passwordless login to the QNX target =="
if [ ! -f "$HOME/.ssh/id_ed25519" ]; then
    ssh-keygen -t ed25519 -N "" -f "$HOME/.ssh/id_ed25519"
fi
echo "Public key: $HOME/.ssh/id_ed25519.pub"

echo "== Done. Next: install QNX SDP 8.0 (docs/SETUP.md, step 4) =="
