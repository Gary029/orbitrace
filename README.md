# Orbitrace

Live timing forensics for satellite flight software on QNX 8.0.

When a task misses its deadline, the late task is often not the guilty one. Orbitrace runs
on the QNX target, detects timing drift before a deadline is missed, follows the wait chain
through the kernel to the thread that actually caused it, contains that thread without a
reset, and saves a black-box trace of the moments before the fault.

> Status: day 1 of the QNX Global Hackathon build (10 December 2026). The build setup and a
> capability probe run on QNX 8.0 in QEMU; the daemon, library and dashboard follow.

## Build and run

| Item | Value |
| --- | --- |
| QNX version | QNX SDP 8.0 (QNX Everywhere) |
| Target | QEMU x86_64, image built with `mkqnximage --type=qemu` |
| Toolchain | `qcc` / `gcc_ntox86_64` through CMake (`cmake/qnx-x86_64.cmake`) |
| Host | Ubuntu 22.04 (tested inside WSL2 on Windows 11) |

Full steps: [docs/SETUP.md](docs/SETUP.md). Short version:

```bash
source scripts/env.sh
bash scripts/image.sh build && bash scripts/image.sh run
bash scripts/build.sh
bash scripts/deploy.sh
```

## Day-1 results on QNX 8.0 (QEMU x86_64, KVM, 2 vCPUs)

`probe/qnx_probe.c` checks, on the target, every QNX mechanism Orbitrace depends on.
Full output: [docs/results/2026-12-10-qemu-probe.txt](docs/results/2026-12-10-qemu-probe.txt).

| Check | Result |
| --- | --- |
| Heartbeat cost (`ClockCycles()` + store) | 8.9 ns per call (target < 1 µs) |
| Another thread's CPU time via `ClockId(pid, tid)` | 50.2 ms read for a 50 ms busy loop |
| Blocked state via `devctl(DCMD_PROC_TIDSTATUS)` | `STATE_MUTEX` and `STATE_SEM` reported correctly |
| Priority inheritance visible in procfs | holder `priority=30`, `real_priority=10` |
| `SchedSet(SCHED_SPORADIC)` CPU cap, budget 2 ms / 10 ms | hog held to 26.8% of its CPU |
| `ThreadCtl(_NTO_TCTL_RUNMASK)` pinning, `tracelogger` present | pass |
| High Availability Manager (`ham`) on the image | not present: Orbitrace uses its own restart supervisor |

9 of 9 checks passed, on two separate boots.

## Repository layout

```
probe/      day-1 QNX capability probe (ClockCycles, ClockId, procfs, SchedSet, runmask)
scripts/    host setup, environment, build, image and deploy scripts
cmake/      QNX x86_64 CMake toolchain
docs/       setup guide
```

## QNX-specific code so far

- `probe/qnx_probe.c`: `ClockCycles()` and `SYSPAGE_ENTRY(qtime)`, `ClockId()` thread CPU clocks,
  `devctl(DCMD_PROC_TIDSTATUS)` thread state and boosted priority, `SchedSet(SCHED_SPORADIC)`,
  `ThreadCtl(_NTO_TCTL_RUNMASK)`.

## Licence

Apache-2.0, see [LICENSE](LICENSE).
