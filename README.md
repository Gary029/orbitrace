# Orbitrace

**Live timing forensics for satellite flight software on QNX 8.0.**

> When a task is late, the late task usually isn't the problem. Orbitrace finds the one that
> is, and contains it before your satellite reboots.

In 1997 Mars Pathfinder kept resetting on Mars: a low-priority task held a shared lock, a
medium-priority task kept it off the CPU, and the high-priority bus task missed its deadline.
Finding that took engineers hours of lab replay with debug tools that never flew.

Orbitrace runs **on the QNX target** and makes that diagnosis while the system keeps running:

1. **Detect**: every periodic task reports each job's timing through a two-call heartbeat;
   Orbitrace raises "deadline at risk" *before* a miss (in-flight overrun, slack, CUSUM shift,
   CPU-time drift).
2. **Blame**: it samples the late thread's state through the QNX kernel and **follows the wait
   chain**: blocked in `MsgSend` → to the server's busy thread → blocked on a lock → to the
   lock holder → starved by whichever thread used the CPU. The verdict names the real culprit.
3. **Contain**: the smallest action on the culprit only: a `SCHED_SPORADIC` CPU budget for a
   hog, a priority boost for a starved lock holder, a supervised restart for a stuck server.
   Every action is logged and undone automatically. No reboot.
4. **Black box**: the kernel tracer runs in ring mode; each incident freezes the last few
   hundred milliseconds into a `.kev` file next to the verdict.
5. **Ground station + AI analyst**: a live dashboard, and Claude turning each verdict into a
   plain-English incident report with a suggested fix, on the ground, never in the flight path.

Category: **Developer Tooling & Host Tools** (QNX Global Hackathon 2026).

## Results (QNX 8.0, QEMU x86_64, KVM, 2 vCPUs)

**Blind fault campaigns: 54 of 60 correct on the current build (two runs of 30), 13 false
alarms in about 11 minutes of clean time.** `campaign` picks the fault, the moment and the gap
at random and writes the answer key to a file `orbitraced` never reads; `ground/score.py`
compares afterwards. Every campaign we ran is listed below, including the bad ones.

| Seed | Build | Correct | False alarms | Report |
| --- | --- | --- | --- | --- |
| 20261215 | current (per-thread schedule streaming) | 27 / 30 | 8 | [campaign-20261215.md](docs/results/campaign-20261215.md) |
| 20261214 | current, with a stricter drift threshold we then reverted | 27 / 30 | 5 | [campaign-20261214.md](docs/results/campaign-20261214.md) |
| 20261213 | before schedule streaming | 30 / 30 | 1 | [campaign-20261213.md](docs/results/campaign-20261213.md) |
| 20261212 | before the late-start fix | 25 / 30 | 1 | [campaign-20261212.md](docs/results/campaign-20261212.md) |
| 20261211 | before the CUSUM reset | 28 / 30 | 3 | [campaign-20261211.md](docs/results/campaign-20261211.md) |
| 20261210 | first build | 29 / 30 | 1 | [campaign-20261210.md](docs/results/campaign-20261210.md) |

The six misses on the current build: two drifts not flagged inside the window (seed 20261214,
under the stricter threshold), one AI spike not flagged and one called self drift, and two
slow-server stalls whose cause was not determined.
Most false alarms are self-drift verdicts on `attitude_ctl` with 1.6 to 5 ms of lateness. The
QEMU guest's CPU time rises whenever the Windows host is busy, and drift detection reads that
as the task slowing down. We have not separated host noise from real drift yet.

Per-fault results of the 30/30 run (seed 20261213):

| Fault injected | Correct verdict | Runs correct | Fault start to verdict, median / worst |
| --- | --- | --- | --- |
| AI spike (prio 52 thread bursts 14 ms) | CPU hog: `ai_preproc` | 6 / 6 | 89 / 121 ms |
| Pathfinder inversion (`PTHREAD_PRIO_NONE` lock) | priority inversion: `hk_logger`, pre-empted by `ai_detector` | 8 / 8 | 111 / 124 ms |
| Slow server (stall inside `bus_server`) | slow server: `bus_server` | 11 / 11 | 80 / 92 ms |
| Drift (critical task's own work grows) | self drift: `attitude_ctl` | 5 / 5 | 419 / 428 ms |

Latency includes the fault taking effect (the next burst, wake-up or request) and the 70%
risk threshold; drift is detected as it ramps.

The early campaigns found real bugs: a CUSUM detector that never reset and rate-limited real
faults, and a demo task that hid late starts by skipping to the newest release, plus an
Orbitrace blind spot for jobs held off the CPU before they start (now "job not started 70%
into its deadline"). Answer keys, verdicts and reports for every seed are in `docs/results/`.

| Measurement | Result | How |
| --- | --- | --- |
| Heartbeat, `ot_job_begin` + `ot_job_end` | 491 ns per job | `tools/otbench`, 1 000 000 iterations |
| Lock registry overhead | +27 ns per lock/unlock (25 to 52 ns) | `tools/otbench` |
| Monitor CPU | 5.3% of one core over a 349 s campaign with schedule streaming and 57 incidents (2.2% before streaming); it runs on CPU 0, the flight software on CPU 1 | `orbictl status`, process CPU-time clock |
| Every QNX mechanism used | 9 / 9 probe checks pass | [docs/results/2026-12-10-qemu-probe.txt](docs/results/2026-12-10-qemu-probe.txt) |
| Codelab program | 75 deadline misses in 683 jobs with `PTHREAD_PRIO_NONE`; 0 in 809 with `PTHREAD_PRIO_INHERIT` | `docs/codelab/inversion.c` |

### The ground station

![Ground station held on a priority-inversion finding: Figure 1 shows the 250 ms schedule with the wait chain drawn from attitude_ctl through bus_server to hk_logger, which ai_detector pre-empts](docs/dashboard.png)

The dashboard draws the live system the way real-time papers draw a schedule: one lane per
flight thread, built from each thread's CPU-time clock (`ClockId(pid, tid)`) sampled every 2 ms,
with the critical task's releases and missed deadlines marked, the culprit's lane flagged, and
its current priority shown, including boosts and sporadic caps that Orbitrace applied.
Freeze, or "Show in Figure 1" on a finding, holds the last 250 ms around the moment of detection
and draws that finding's wait chain lane to lane. Each finding leads with the culprit, then the
wait chain, the action taken, and an incident report. The page loads nothing from the network;
its typeface, TeX Gyre Heros (GUST Font License), is served by the ground station itself.

## How it works

On the target, the demo flight software runs on CPU 1 and the monitor on CPU 0:

- **Flight software (CPU 1):** `attitude_ctl` (prio 50, 10 ms period) calls `bus_server` by
  `MsgSend` every job. `bus_server` guards its telemetry store with `telemetry_lock`, a
  `PTHREAD_PRIO_NONE` mutex it shares with `hk_logger` (prio 10). `ai_detector` (prio 30, with a
  prio 52 pre-processing thread) and `telemetry_replay` (prio 35) share the CPU.
  `fsw_launch` starts all five and restarts any that dies.
- **Heartbeats:** each job calls `ot_job_begin`/`ot_job_end`, which write into the shared
  memory region `/orbitrace`; wrapped locks record their holder and waiters there too.
- **Monitor (CPU 0):** `orbitraced` reads the job rings every 2 ms (sampler, prio 60), walks
  wait chains through `/proc` when a task is at risk (blamer, 59), applies and undoes actions
  with `SchedSet` (58), and sends 10 Hz telemetry plus each verdict to the ground over UDP.
- **Ground:** `ground/server.py` receives UDP on port 5555, serves the dashboard on port 8080,
  and sends commands back on 5556.

| Part | Path | What it is |
| --- | --- | --- |
| Heartbeat library | [`lib/liborbitrace`](lib/liborbitrace) | `ot_job_begin/end`, lock registry, shared memory `/orbitrace` |
| Daemon | [`daemon/`](daemon) | `sampler.c` detect · `blame.c` wait-chain walk · `actuate.c` contain · `report.c` black box, UDP, command channel |
| Demo flight software | [`demo/fsw`](demo/fsw) | 5 processes + `fsw_launch` supervisor + `fsw_inject` |
| Tools | [`tools/`](tools) | `orbictl` (QNX named channel), `campaign` (blind fault campaign), `otbench` (library cost), `thrcpu` (one thread's CPU share) |
| Ground | [`ground/`](ground) | `server.py` dashboard, `analyst.py` Claude incident reports, `score.py` campaign scoring |
| Probe | [`probe/`](probe) | day-1 check of every QNX mechanism used |
| Codelab | [`docs/codelab`](docs/codelab/catch-a-priority-inversion.md) | "Catch a priority inversion on QNX 8.0 in 30 minutes" |

### QNX technologies used (evidence of QNX use)

| QNX feature | Where | Why it matters |
| --- | --- | --- |
| `devctl(DCMD_PROC_TIDSTATUS)` thread state, `priority` vs `real_priority`, `blocked.connect.pid` | [`daemon/procinfo.c`](daemon/procinfo.c), [`daemon/blame.c`](daemon/blame.c) | Who is blocked on whom, for any thread, from user space |
| Per-thread CPU-time clocks `ClockId(pid, tid)` | [`daemon/procinfo.c`](daemon/procinfo.c) | CPU used by every thread during the late window |
| Message passing: `name_attach`, `MsgSend`/`MsgReceive`, pulses with priority | [`demo/fsw/bus_server.c`](demo/fsw/bus_server.c), [`demo/fsw/attitude_ctl.c`](demo/fsw/attitude_ctl.c), [`tools/orbictl.c`](tools/orbictl.c) | Waits through servers are kernel-visible, so blame can follow them |
| `SchedSet()` with `SCHED_SPORADIC` budgets and priority boosts | [`daemon/actuate.c`](daemon/actuate.c) | Containment without killing or rebooting |
| Kernel tracer in ring mode (`tracelogger -r`, `TraceEvent`) | [`daemon/report.c`](daemon/report.c) | Always-on black box, frozen per incident |
| Runmask pinning `ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET_INHERIT)` | [`lib/liborbitrace/orbitrace.c`](lib/liborbitrace/orbitrace.c) | Monitor on CPU 0, flight software on CPU 1 |
| Process-shared `PTHREAD_PRIO_NONE` mutex | [`demo/fsw/fsw_common.c`](demo/fsw/fsw_common.c) | Recreates the Pathfinder configuration on purpose |
| `mkqnximage --type=qemu`, `qcc gcc_ntox86_64` | [`scripts/`](scripts), [`cmake/`](cmake) | Builds and boots the target |

Adaptive partitioning is not used: QNX 8.0 no longer supports it; sporadic scheduling gives
per-thread budgets instead.

## Build and run

| Item | Value |
| --- | --- |
| QNX version | QNX SDP 8.0 (QNX Everywhere, free non-commercial licence) |
| Target | QEMU x86_64, 2 vCPUs, KVM, image built with `mkqnximage --type=qemu` |
| Toolchain | `qcc` / `gcc_ntox86_64` (GCC 12.2) through CMake (`cmake/qnx-x86_64.cmake`) |
| Host | Ubuntu 22.04 (tested inside WSL2 on Windows 11); Python 3.10 for the ground station |

Full first-time setup: [docs/SETUP.md](docs/SETUP.md). Then:

```bash
# terminal 1: the QNX target
source scripts/env.sh
bash scripts/image.sh build
bash scripts/image.sh run                 # keep open

# terminal 2: build, deploy, start
source scripts/env.sh
bash scripts/build.sh && bash scripts/deploy.sh
ssh root@$(bash scripts/image.sh ip) sh /data/orbitrace/bin/target-run.sh start

# terminal 3: ground station
python3 ground/server.py                  # open http://localhost:8080
```

Inject a fault from the dashboard, or on the target:
`/data/orbitrace/bin/fsw_inject <ai-spike|inversion|slow-server|drift>`;
check with `/data/orbitrace/bin/orbictl status`. Reproduce the results table:
`bash scripts/bench.sh 30`.

**AI incident reports** use Claude Opus 5.5 through the Anthropic Python SDK
(`pip install anthropic`, then `ant auth login` or `ANTHROPIC_API_KEY`). Without credentials
the dashboard uses a fixed template, so nothing depends on the network. The results above were
recorded with the template; the Claude path needs credentials on the ground machine.

## Honest limits

- Measured on QEMU with KVM, not flight hardware; detection thresholds are relative to each
  task's learned baseline, so they adapt, but absolute numbers will differ on a real board.
- The four demo faults are injected by us; the blind campaign hides which one and when.
- Wait chains are followed through message passing and through locks that use the
  liborbitrace wrappers (semaphores and `PTHREAD_PRIO_NONE` mutexes have no kernel-visible
  owner). Kernel-only waits (interrupts, page faults) are reported as "unknown".
- The black box needs `tracelogger` on the image (present in `mkqnximage` images).

## Licence

Apache-2.0, see [LICENSE](LICENSE). Built for the QNX Global Hackathon 2026 with an AI coding
assistant (Claude Code); design decisions, testing and responsibility are the author's.
