#!/usr/bin/env bash
# One-time setup of the Ubuntu 22.04 (WSL2) build host for Orbitrace.
# Run inside Ubuntu:  bash scripts/host-setup.sh
set -euo pipefail

echo "== Installing host packages (QEMU, build tools, Python) =="
sudo apt-get update
sudo apt-get install -y qemu-system-x86 qemu-utils cmake make build-essential \
    python3 python3-venv python3-pip openssh-client rsync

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
