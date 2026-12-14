## Inspiration

In 1997, Mars Pathfinder kept rebooting on Mars. A low-priority task held a shared lock, a
medium-priority task kept it off the CPU, and the high-priority bus task missed its deadline. The
watchdog reset the spacecraft again and again, and finding the cause took engineers hours of lab
replay with debug tools that never flew.

Real-time systems still fail this way. **The task that misses its deadline is usually not the task
that is broken.** A watchdog tells you *that* the control loop was late, never *why*. We wanted a
tool that runs on the target, follows the whole wait chain live, answers "who made it late?" while
the system keeps running, and fixes the cause without a reboot. QNX 8.0 makes that possible from
user space, so we built it there.

## What it does

Orbitrace is a daemon (`orbitraced`) and a small library for QNX 8.0. Each periodic task reports
its jobs with two calls (491 ns per job). Orbitrace then:

1. **Detects** a deadline at risk *before* it is missed: in-flight overrun, slack, a CUSUM shift,
   CPU-time drift, against a baseline learned per mission mode and power state.
2. **Blames**: it samples the late thread through the QNX kernel and follows the wait chain:
   blocked in `MsgSend` to a server, the server's busy thread, the lock it waits on, the lock
   holder, the thread starving it. The verdict names the real culprit and the cause: CPU hog,
   priority inversion, slow server, self drift, a task **hung** or **runaway** after a radiation
   upset, or a platform stall where no flight task is to blame.
3. **Contains** with the smallest action on the culprit only: a `SCHED_SPORADIC` CPU budget, a
   priority boost for a starved lock holder, a rate-monotonic reorder, a restart of a stuck task.
   Every action is logged and undone automatically. No reboot.
4. **Escalates**: each action is followed up. If the critical task keeps missing, or the hardware
   watchdog is about to fire, it asks the mission's mode manager for safe mode.
5. **Keeps a black box**: the QNX kernel tracer runs in ring mode and is frozen per incident.

Here is one real verdict from the QNX target, a Pathfinder-style priority inversion:

![A real verdict: attitude_ctl was 77.8 ms late because it was blocked in MsgSend to bus_server, which waited on telemetry_lock held by hk_logger, which was starved by ai_detector. Orbitrace boosted hk_logger until it released the lock](https://raw.githubusercontent.com/Gary029/orbitrace/main/docs/submission/gallery/wait-chain.png)

The demo is a small satellite flight software on QNX: a 100 Hz attitude loop, navigation,
housekeeping, an AI payload, mission modes, a hardware watchdog and eclipse. It talks to the ground
the way satellites do: findings wait on board and go down during passes as **CCSDS Space Packets
with ECSS PUS-C telemetry**; commands go up as CCSDS telecommands, verified on board with PUS
service 1 reports, and the automatic responses are a PUS service 19 event-action table the ground
can switch per cause.

The ground station shows every thread's live schedule, the response time with the predicted
1-in-10⁹ worst case, the satellite on its real orbit in 3D (eclipse, the South Atlantic Anomaly,
packets on the link), control-room alarms with acknowledgement and sound, and plain-English incident
reports written by Claude.

**Try it in two minutes, no QNX needed:** a recorded session from the QNX target plays into the
real dashboard:

```sh
git clone https://github.com/Gary029/orbitrace && cd orbitrace/ground
python3 server.py --replay ../docs/replay/orbitrace-session.jsonl.gz
# open http://localhost:8080
```

## How we built it

C on **QNX SDP 8.0**, built with `qcc` (`gcc_ntox86_64`, GCC 12.2) through CMake, running on a
**QEMU x86_64** image made with `mkqnximage` (2 vCPUs, KVM). The monitor runs on CPU 0 and the
flight software on CPU 1. The ground station is Python 3 with a dependency-free web dashboard
(three.js for the 3D view, served locally, no network).

Where reviewers can verify the QNX connection:

| QNX feature | File |
| --- | --- |
| `devctl(DCMD_PROC_TIDSTATUS)`: thread state, `priority` vs `real_priority`, `blocked.connect.pid` | `daemon/procinfo.c`, `daemon/blame.c` |
| Per-thread CPU-time clocks `ClockId(pid, tid)` | `daemon/procinfo.c`, `daemon/sampler.c` |
| Message passing: `name_attach`, `MsgSend`/`MsgReceive`, pulses with priority | `demo/fsw/bus_server.c`, `demo/fsw/attitude_ctl.c`, `daemon/report.c` |
| `SchedSet()` with `SCHED_SPORADIC` budgets and priority boosts | `daemon/actuate.c` |
| Kernel tracer in ring mode (`tracelogger`) as a black box | `daemon/report.c` |
| Runmask pinning with `ThreadCtl` | `lib/liborbitrace/orbitrace.c` |
| Process-shared `PTHREAD_PRIO_NONE` mutex (the Pathfinder configuration) | `demo/fsw/fsw_common.c` |
| Target image and toolchain | `scripts/`, `cmake/qnx-x86_64.cmake` |
| NASA core Flight System on QNX 8.0, monitored by Orbitrace | `integrations/cfs/` |

The containment logic (`daemon/actuate.c`) is checked with the **CBMC** model checker (`verify/`,
ten proofs). The ground station also speaks **MCP**, so Claude can answer "why did attitude_ctl
miss its deadlines?", and exports **OpenTelemetry**. We also wrote a codelab, *Catch a priority
inversion on QNX 8.0 in 30 minutes*, where every command and output was run on the target.

## Challenges we ran into

- **Message-driven priority.** A thread woken by a timer pulse runs at the pulse's priority, so
  our first reorder of a pulse-driven task was undone at its next tick. Orbitrace's own follow-up
  caught it (the task kept missing) and escalated. That is how we learned it.
- **Telling a fault from the platform.** The QEMU host sometimes stalls both virtual CPUs.
  Orbitrace's own 2 ms sampler runs on the other CPU; when it loses the same time, the miss is
  reported as a platform stall and no flight task is blamed.
- **False alarms.** Drift is only called drift when the CPU time per job stays high *and keeps
  rising* for 400 ms; separate baselines per mission mode and eclipse stop normal changes from
  alarming.
- **Acting safely.** The model checker found three real bugs in the containment code: a reorder
  that could *raise* a critical task whose priority had dropped, a sporadic budget lost on undo,
  and a rate limit that ignored an escalation at clock zero. All fixed; all ten proofs pass.

## Accomplishments that we're proud of

- **Blind campaigns** (the fault, the moment and the gap picked at random; the answer key never
  seen by Orbitrace), all seven fault types: **30 of 30** correct with **0 false alarms** on the
  recorded run; every radiation upset (11 of 11) diagnosed and restarted, median 198 to 262 ms.
- **Containment works**: on the same 30 blind faults, lost control cycles fell from 929 to 108
  (**88% fewer**) and watchdog resets from 5 to 0.

![Bar chart: control cycles lost per fault type, advise-only versus containment on, over the same 30 blind faults](https://raw.githubusercontent.com/Gary029/orbitrace/main/docs/submission/gallery/containment.png)

- **Cheap enough to fly**: 491 ns per job for the heartbeat; the monitor uses 2 to 3% of one core.
- NASA's core Flight System running on QNX 8.0 with Orbitrace watching its apps.
- Every campaign we ran is published in the repository, including the bad ones.

## What we learned

The QNX kernel already exposes almost everything a root-cause tool needs, live and from user
space: who is blocked on whom, at what priority, and how much CPU each thread really used. The
hard part is judgement: when the evidence is strong enough to act, and what the smallest safe
action is. Writing those rules down so a model checker could verify them made the code better.

## What's next for Orbitrace: live timing forensics for QNX 8.0

- Run on a Raspberry Pi 5 and flight-like hardware.
- Authenticated telecommands (CCSDS SDLS).
- Package liborbitrace for other QNX domains. Nothing in the daemon is satellite-specific: the same
  wait-chain blame and containment apply to a driver-assistance pipeline whose camera server
  stalls, a surgical robot's control loop starved by a logging thread, or a PLC scan cycle behind a
  lock held by a diagnostics task.
