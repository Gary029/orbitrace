# Devpost submission text

Paste each section into the matching Devpost field. Category: **Developer Tooling & Host Tools**.

---

## Project name (60 max)

Orbitrace: live timing forensics for QNX 8.0

## Elevator pitch (200 max)

When a real-time task misses its deadline, Orbitrace finds the thread that made it late and
contains it live on QNX 8.0, before the watchdog reboots your satellite.

## Thumbnail

`docs/submission/thumbnail.png` (1500x1000, 3:2)

## Tagline (one line)

Live timing forensics for QNX 8.0: when a task is late, Orbitrace names the thread that made it
late, contains it, and proves it on a satellite flight software demo.

## Inspiration

In 1997 Mars Pathfinder kept resetting on Mars. A low-priority task held a shared lock, a
medium-priority task kept it off the CPU, and the high-priority bus task missed its deadline. The
watchdog rebooted the spacecraft again and again, and finding the cause took engineers hours of
lab replay with debug tools that never flew.

Real-time systems still fail this way: the task that misses its deadline is usually not the task
that is broken. We wanted a tool that runs on the target, sees the whole wait chain live, and
answers "who made it late?" while the system keeps running.

## What it does

Orbitrace is a daemon (`orbitraced`) and a small library for QNX 8.0. Each periodic task reports
its jobs with two calls; Orbitrace then:

1. **Detects** a deadline at risk before it is missed: in-flight overrun, slack, a CUSUM shift,
   CPU-time drift, against a baseline learned per mission mode and power state.
2. **Blames**: samples the late thread through the QNX kernel and follows the wait chain:
   blocked in `MsgSend` to a server, the server's busy thread, the lock it waits on, the lock
   holder, the thread starving it. The verdict names the real culprit and the cause: CPU hog,
   priority inversion, slow server, self drift, a task hung or runaway after a radiation upset,
   or a platform stall where no flight task is to blame.
3. **Contains** with the smallest action on the culprit only: a `SCHED_SPORADIC` budget, a
   priority boost for a starved lock holder, a rate-monotonic reorder, a supervised restart.
   Every action is logged and undone automatically. No reboot.
4. **Escalates**: each action is followed up; if the critical task keeps missing, or the hardware
   watchdog is about to fire, it asks the mission's mode manager for safe mode.
5. **Keeps a black box**: the QNX kernel tracer runs in ring mode and is frozen per incident.

The demo is a small satellite flight software on QNX: a 100 Hz attitude loop, navigation,
housekeeping, a payload, mission modes, a hardware watchdog, eclipse. It talks to the ground the
way satellites do: findings wait on board and go down during passes as **CCSDS Space Packets with
ECSS PUS-C telemetry**; commands go up as CCSDS telecommands, verified on board with PUS service 1
reports, and the automatic responses are a PUS service 19 event-action table the ground can switch
per cause. The ground station shows live per-thread schedules, response times with the predicted
1-in-10⁹ worst case, the satellite on its real orbit in 3D, alarms with acknowledgement and sound,
and plain-English incident reports.

## How we built it (and where QNX is used)

C on QNX SDP 8.0, built with `qcc` (`gcc_ntox86_64`) through CMake, running on a QEMU x86_64 image
made with `mkqnximage`. The ground station is Python 3 with a dependency-free web dashboard
(three.js for the 3D view, served locally). Reviewers can verify the QNX connection here:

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
| NASA core Flight System ported to QNX 8.0, monitored by Orbitrace | `integrations/cfs/` |

The containment logic (`daemon/actuate.c`) is checked by bounded model checking with CBMC
(`verify/`); the ground station also speaks MCP (so Claude can answer questions about the system)
and exports OpenTelemetry.

## Challenges we ran into

- **Message-driven priority.** A thread woken by a timer pulse runs at the pulse's priority, so
  our first reorder of a pulse-driven task was undone at its next tick. Orbitrace's own follow-up
  caught it (the task kept missing) and escalated; the task now sleeps on `clock_nanosleep`.
- **Telling a fault from the platform.** The QEMU host sometimes stalls both virtual CPUs. Orbitrace's
  own 2 ms sampler runs on the other CPU; when it loses the same time, the miss is reported as a
  platform stall and no flight task is blamed.
- **False alarms.** Drift is only called drift when the CPU time per job stays high and keeps
  rising for 400 ms; separate baselines per mode and eclipse stop normal changes from alarming.
- **The model checker found real bugs**: a reorder that could raise a critical task whose
  priority had dropped, a sporadic budget lost on undo, and a rate limit that ignored an
  escalation at clock zero. All fixed; all proofs pass.

## Accomplishments that we're proud of

- Blind campaigns (the fault, the moment and the gap picked at random, the answer key never seen
  by Orbitrace), all seven fault types: 30 of 30 and 27 of 30 on the two latest seeds, every
  radiation upset diagnosed and restarted, zero false alarms, zero watchdog resets.
- Containment on vs advise-only on the same blind sequence: lost control cycles from 929 to 108
  (88 % fewer) and watchdog resets from 5 to 0.
- Monitoring costs about 2 to 3.5 % of one core.
- NASA's core Flight System running on QNX 8.0 with Orbitrace watching its apps.

## What we learned

The QNX kernel already exposes almost everything a root-cause tool needs, live and from user
space: who is blocked on whom, at what priority, and how much CPU each thread really used. The
hard part is judgement: when the evidence is strong enough to act, and what the smallest safe
action is. Writing that down as rules a model checker can verify made the code better.

## What's next

- Run on a Raspberry Pi 5 and real flight-like hardware.
- Authenticated telecommands (CCSDS SDLS).
- Packaging liborbitrace for other QNX domains: the same wait-chain blame applies to any QNX
  system with deadlines, from driver-assistance pipelines to surgical robots and PLCs.

## Built with

QNX SDP 8.0, QNX QEMU target (mkqnximage), C, CMake, qcc, Python, three.js, satellite.js, CBMC,
NASA cFS, CCSDS / ECSS PUS-C, MCP, OpenTelemetry.

## Build and run instructions (for the form)

- **QNX version:** QNX SDP 8.0 (QNX Everywhere, non-commercial licence)
- **Target:** QEMU x86_64, 2 vCPUs, KVM, image built with `mkqnximage --type=qemu`
- **Toolchain:** `qcc` / `gcc_ntox86_64` (GCC 12.2) through CMake (`cmake/qnx-x86_64.cmake`)
- **Steps:** see the README, "Build and run" and `docs/SETUP.md`. Without QNX, the recorded
  session plays into the real dashboard: `cd ground && python3 server.py --replay ../docs/replay/orbitrace-session.jsonl.gz`.

## Links

- Repository: https://github.com/Gary029/orbitrace (Apache-2.0)
- Video: https://youtu.be/YU9sUSstTk8 (public)
- Codelab (paste into the **Best Codelab / Tutorial** field): https://github.com/Gary029/orbitrace/blob/main/docs/codelab/catch-a-priority-inversion.md
  "Catch a priority inversion on QNX 8.0 in 30 minutes": recreate the Mars Pathfinder bug,
  diagnose it with `devctl(DCMD_PROC_TIDSTATUS)`, `ClockId()` and the mutex's owner field,
  fix it live with `SchedSet()` (75 deadline misses down to 14), then properly with
  `PTHREAD_PRIO_INHERIT` (0). Every command and output was run on QNX 8.0 under QEMU.

## Additional info page (for judges, not public)

**Is your project new?** New (first commit 10 Dec 2026). "If it existed before": N/A

**Category:** Developer Tooling & Host Tools

**Repository:** https://github.com/Gary029/orbitrace

**Build and run instructions:**

QNX version: QNX SDP 8.0 (QNX Everywhere, free non-commercial licence).
Target: QEMU x86_64 (2 vCPUs, KVM), image built with mkqnximage --type=qemu.
Toolchain: qcc with the gcc_ntox86_64 target (GCC 12.2), driven by CMake (cmake/qnx-x86_64.cmake). Host: Ubuntu 22.04 (tested in WSL2 on Windows 11), Python 3.10 for the ground station.

Steps (full first-time setup in docs/SETUP.md):
1. source scripts/env.sh && bash scripts/image.sh build && bash scripts/image.sh run   (boots the QNX target; keep open)
2. source scripts/env.sh && bash scripts/build.sh && bash scripts/deploy.sh
3. ssh root@$(bash scripts/image.sh ip) sh /data/orbitrace/bin/target-run.sh start
4. python3 ground/server.py, then open http://localhost:8080 and inject faults from the dashboard (or /data/orbitrace/bin/fsw_inject <fault> on the target).

Without QNX: cd ground && python3 server.py --replay ../docs/replay/orbitrace-session.jsonl.gz plays a recorded QNX session into the same dashboard.

**How the project meets the main technology requirement:**

Orbitrace runs on QNX 8.0 (QEMU x86_64 target). It is a daemon (orbitraced) and a library (liborbitrace) built with QNX SDP 8.0, plus demo flight software that runs on the same target.

Products and QNX features used, and where to look:
- QNX SDP 8.0 via QNX Everywhere: the SDK, headers and libraries everything is built against.
- qcc (gcc_ntox86_64): compiles every target binary, through CMake (cmake/qnx-x86_64.cmake, scripts/build.sh).
- mkqnximage: builds and boots the QEMU target image (scripts/image.sh).
- Neutrino kernel thread introspection, devctl(DCMD_PROC_TIDSTATUS): reads any thread's state, priority, real priority and what it is blocked on (blocked.connect.pid). This is how Orbitrace follows a wait chain. daemon/procinfo.c, daemon/blame.c (walk, investigate).
- Per-thread CPU-time clocks, ClockId(pid, tid): which thread used the CPU while the late task waited. daemon/procinfo.c, daemon/sampler.c.
- Neutrino message passing (name_attach, MsgSend/MsgReceive, pulses): the demo's telemetry server and the orbictl control channel; blocked-in-MsgSend is what blame follows across processes. demo/fsw/bus_server.c, tools/orbictl.c, daemon/report.c.
- SchedSet() with SCHED_SPORADIC budgets and priority boosts: containment without a reboot. daemon/actuate.c (actuate, undo_all).
- Kernel tracer in ring mode (tracelogger, TraceEvent): the per-incident black box (.kev files). daemon/report.c.
- ThreadCtl runmask pinning: monitor on CPU 0, flight software on CPU 1. lib/liborbitrace/orbitrace.c.
- Process-shared PTHREAD_PRIO_NONE mutex: recreates the Mars Pathfinder bug on purpose. demo/fsw/fsw_common.c.
- NASA core Flight System ported to QNX 8.0 and monitored by Orbitrace (upstream https://github.com/nasa/cFS, our patch in integrations/cfs/qnx-port.patch).

Evidence it runs on QNX: probe/qnx_probe.c checks every mechanism above on the target (9/9 pass, docs/results/2026-12-10-qemu-probe.txt); all campaign results in docs/results/ were measured on the QNX target; the README shows uname -a and pidin output from the target; the video shows the target terminal and live faults.

**Codelab:** https://github.com/Gary029/orbitrace/blob/main/docs/codelab/catch-a-priority-inversion.md

**AI tools used:** Claude Code (Anthropic, Claude Opus models) as a coding assistant for writing, testing and documenting the code; design decisions, testing on the QNX target and responsibility are the author's. Inside the product, the ground station uses the Claude API (Anthropic Python SDK) to turn each verdict into a plain-English incident report (optional; a fixed template is used without credentials), and an MCP server lets Claude query findings. Nothing AI runs on the QNX target or in the flight path.
