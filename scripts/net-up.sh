#!/usr/bin/env bash
# Make sure libvirt's virbr0 network (bridge + DHCP) is up for the QNX VM.
# Under WSL2, Ubuntu can be restarted in the background; afterwards virbr0 may still
# exist while libvirt's dnsmasq (DHCP) is gone, and the VM then never gets an IP.
set -u
if pgrep -f 'dnsmasq.*libvirt/dnsmasq/default.conf' >/dev/null; then
    echo "virbr0 DHCP: running"
    exit 0
fi
echo "virbr0 DHCP not running: resetting libvirt's default network"
sudo ip link set virbr0 down 2>/dev/null || true
sudo brctl delbr virbr0 2>/dev/null || true
sudo virsh net-start default </dev/null
pgrep -f 'dnsmasq.*libvirt/dnsmasq/default.conf' >/dev/null && echo "virbr0 DHCP: running"
