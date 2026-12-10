# Day-1 setup: QNX SDP 8.0 + QEMU target on Windows 11 (via WSL2)

QNX SDP 8.0 supports Windows 10/11 and Ubuntu 22.04 hosts, but `mkqnximage` documents
QEMU targets only on an Ubuntu host. So the build host is **Ubuntu 22.04 inside WSL2**,
and the target is **QNX 8.0 x86_64 in QEMU**, launched from that Ubuntu.

| Item | Value |
| --- | --- |
| QNX version | QNX SDP 8.0 (QNX Everywhere, free non-commercial licence) |
| Target | QEMU x86_64 virtual machine built with `mkqnximage --type=qemu` |
| Toolchain | `qcc -Vgcc_ntox86_64` (via CMake toolchain `cmake/qnx-x86_64.cmake`) |
| Build host | Ubuntu 22.04 on WSL2, Windows 11 |

## 1. Get the free QNX licence (you, about 30 minutes)

1. Create a myQNX account at qnx.com and verify your email.
2. Request the free licence at https://www.qnx.com/getqnx (it can take up to 30 minutes).
3. In the myQNX **License Manager**, accept the licence, then deploy it to the same email.

## 2. Install Ubuntu 22.04 on WSL2 (Windows PowerShell)

```powershell
wsl --install -d Ubuntu-22.04
```

Open Ubuntu, create your Linux user, then check hardware acceleration:

```bash
ls -l /dev/kvm
```

If `/dev/kvm` is missing, create `C:\Users\<you>\.wslconfig` with:

```ini
[wsl2]
nestedVirtualization=true
```

then run `wsl --shutdown` in PowerShell and reopen Ubuntu.

## 3. Host packages (Ubuntu)

```bash
cd /mnt/c/Users/marve/orbitrace
bash scripts/host-setup.sh
```

## 4. Install QNX SDP 8.0 (Ubuntu)

1. Download the **QNX Software Center 2.0** Linux installer from your myQNX account and run it
   in Ubuntu (Windows 11 shows Linux GUI apps through WSLg).
2. Sign in, choose **Add Installation**, select
   **QNX Software Development Platform SDP 8.0 > QNX Software Development Platform SDP 8.0**,
   install to `~/qnx800` with the **Conservative** installation policy.

## 5. Build and boot the QEMU target (terminal 1)

```bash
cd /mnt/c/Users/marve/orbitrace
source scripts/env.sh          # set QNX_SDP_DIR first if SDP is not in ~/qnx800
bash scripts/image.sh build    # about 10 seconds
bash scripts/image.sh run      # keep this terminal open while you work
```

`host-setup.sh` installs libvirt, whose `virbr0` bridge gives the VM an address by DHCP
(this is what `mkqnximage`'s QEMU launcher expects). Two WSL2 quirks are handled by the scripts:

- WSL2 stops background processes when the command that started them exits, so
  `image.sh run` stays in the foreground for as long as the VM runs.
- If Ubuntu was restarted in the background, `virbr0` can survive while libvirt's DHCP
  server is gone, and the VM then never gets an IP. `scripts/net-up.sh` (called by
  `image.sh run`) detects this and resets the network.

Built images have users `root`, `qnxuser` and `user1`..`user6`; each password equals its
user name. With `--ssh-ident`, root logs in without a password.

## 6. Build and run the day-1 probe (terminal 2)

```bash
cd /mnt/c/Users/marve/orbitrace && source scripts/env.sh
bash scripts/image.sh ip       # the VM's address from libvirt's DHCP leases
bash scripts/build.sh
bash scripts/deploy.sh         # copies qnx_probe to the target, runs it as root
```

The output is saved to `build/probe-result.txt`. It answers the PRD's day-1 questions:
clock and heartbeat cost, per-thread CPU clocks, procfs blocked states, visible priority
inheritance, sporadic CPU capping, runmask pinning, and whether `tracelogger` and `ham`
are on the image.
