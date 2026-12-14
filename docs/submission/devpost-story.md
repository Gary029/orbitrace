## Inspiration

In 1997, Mars Pathfinder kept rebooting on Mars. Its high-priority bus task missed its deadline
because a low-priority task held a shared lock and a medium-priority task kept that holder off the
CPU. The watchdog reset the spacecraft again and again. The bug was found only after hours of lab
replay with debug tools that never flew.

That story holds the problem we set out to solve: **the task that misses its deadline is usually
not the task that is broken.** A watchdog tells you *that* the control loop was late, never *why*,
and its only remedy is a reboot. We wanted the opposite: a monitor that lives on the target,
answers "who made it late?" within a fraction of a second, and removes the cause while the system
keeps flying.

That needs an operating system that will tell a user-space program, live, which thread is blocked
on which, at what priority, and how much CPU each one really used, and that lets it change another
thread's scheduling safely. QNX 8.0 does all of that, so we built it there.

## What it does

Orbitrace runs on the QNX target next to the software it protects. Each periodic task adds two
calls per job (491 ns in total); from then on, Orbitrace finds the cause of every late job and
contains it with the smallest possible action. The clearest way to show it is one real incident
from our QNX target.

**For QNX developers, it is a timing debugger.** Run your system under Orbitrace during
integration and every missed deadline arrives with its cause, the wait chain that proves it, and
a kernel trace of the moment in tracelogger's standard `.kev` format (readable with
`traceprinter` or the System Profiler). The repository also ships the tools we used to test our
own work: `fsw_inject` to inject faults, `campaign` to run blind fault campaigns with a hidden
answer key, `otbench` to measure the instrumentation cost, and an MCP server so you can ask Claude
about the findings. Because it is cheap enough to stay in the build (491 ns per job, 2 to 3% of
one core), the same daemon can then fly with the system and protect it.

### One incident, start to finish

The demo flight software runs a 100 Hz attitude loop (`attitude_ctl`, priority 50, 10 ms deadline).
We inject the Pathfinder fault: the housekeeping logger takes a lock it shares with the telemetry
server, and the AI payload starts using the CPU.

1. **Detect, before the miss.** Orbitrace's sampler reads every task's job timing from shared
   memory every 2 ms. When `attitude_ctl`'s job is still running past 70% of its deadline, it is
   flagged *at risk* before anything has actually failed.
2. **Blame, by asking the kernel.** Orbitrace reads the late thread's state 40 times, 0.5 ms apart,
   through `devctl(DCMD_PROC_TIDSTATUS)`, and follows the chain hop by hop: `attitude_ctl` is
   blocked in `MsgSend` to `bus_server` (QNX names the server in `blocked.connect.pid`);
   `bus_server` waits on `telemetry_lock`; the lock is held by `hk_logger` at priority 10, which is
   READY but not running; per-thread CPU clocks (`ClockId`) show `ai_detector` (priority 30) took
   83% of the window. All 40 samples agree: **priority inversion, culprit `hk_logger`.**
3. **Contain, with the smallest action.** 71 ms after detection, Orbitrace raises `hk_logger` to
   priority 50 with `SchedSet()` until it releases the lock (priority inheritance, applied from
   outside), then puts it back. The payload is not touched. No reboot.
4. **Follow up.** If `attitude_ctl` kept missing, or its watchdog kicks stopped, Orbitrace would ask
   the mode manager for safe mode, at most once every 20 s.
5. **Record.** The QNX kernel tracer runs in ring mode; the last few hundred milliseconds are frozen
   into a `.kev` file next to the verdict.

![A real verdict: attitude_ctl was 77.8 ms late because it was blocked in MsgSend to bus_server, which waited on telemetry_lock held by hk_logger, which was starved by ai_detector. Orbitrace boosted hk_logger until it released the lock](https://raw.githubusercontent.com/Gary029/orbitrace/main/docs/submission/gallery/wait-chain.png)

### Every cause, and what it does about each

The same pipeline handles seven kinds of failure. The evidence always comes from the kernel, and
the action always targets the culprit, never the task being protected:

| Cause | How QNX reveals it | What Orbitrace does |
| --- | --- | --- |
| CPU hog | the late task is READY; one thread's CPU clock took the window | caps the hog with a `SCHED_SPORADIC` budget (1 ms per 10 ms) for 8 s |
| Priority inversion | blocked on a lock whose holder is READY and starved | boosts the holder until it releases the lock |
| Slow server | blocked in `MsgSend`; the server's thread is busy | restarts the server under supervision |
| Rate-monotonic mistake | a slow rate group outranks a fast one | lowers the slow task's priority (only ever lowers it) |
| Radiation upset: runaway | a task stuck in one job for over 10× its normal time, using ≥ 50% CPU | restarts that task alone |
| Radiation upset: hung | stuck the same way, but under 5% CPU and blocked on nothing traceable | restarts that task alone |
| Self drift / platform stall | the task's own CPU per job keeps rising / Orbitrace's sampler on the *other* CPU lost the same time | advises only: no flight task is to blame |

Every action is logged, followed up and undone automatically.

### Built for how missions actually run

- **No false alarms from normal operation.** Timing baselines are learned separately for each
  mission mode (safe, nominal, imaging, downlink) and for eclipse, when the satellite runs on
  battery and the processor slows. A CUSUM detector catches shifts; drift must stay above 1.3× the
  baseline *and keep rising* for 400 ms.
- **Worst case, estimated on board.** Maxima of blocks of 50 response times are fitted with a
  Gumbel distribution to estimate the response exceeded once in 10⁹ jobs, per task and per mode.
- **Talking to the ground like a real satellite.** Findings wait on board and go down during
  passes as **CCSDS Space Packets with ECSS PUS-C telemetry** (CRC-checked). Commands go up as CCSDS
  telecommands, are checked on board and answered with PUS service 1 verification reports; a
  corrupted command is rejected. The automatic responses form a PUS service 19 event-action table
  the ground can switch per cause.
- **A ground station for people.** Every thread's live schedule, response times against the
  predicted worst case, the satellite on its real orbit in 3D, control-room alarms with
  acknowledgement and sound, and plain-English incident reports written by Claude.

**Try it in two minutes, no QNX needed:** a recorded session from the QNX target plays into the
real dashboard:

```sh
git clone https://github.com/Gary029/orbitrace && cd orbitrace/ground
python3 server.py --replay ../docs/replay/orbitrace-session.jsonl.gz
# open http://localhost:8080
```

## How we built it

**On the target.** C on **QNX SDP 8.0**, built with `qcc` (`gcc_ntox86_64`, GCC 12.2) through
CMake, running on a **QEMU x86_64** image made with `mkqnximage` (2 vCPUs, KVM). The flight software
is pinned to CPU 1 and the monitor to CPU 0 with runmasks, so watching never steals time from the
work being watched. `orbitraced` has three real-time threads above everything it monitors: the
sampler (priority 60), the blamer (59) and the actuator (58). Tasks report through a shared-memory
region (`/orbitrace`); wrapped locks record their holder and waiters there too.

**Where reviewers can verify the QNX connection:**

| QNX feature | Why it matters | File |
| --- | --- | --- |
| `devctl(DCMD_PROC_TIDSTATUS)`: state, `priority` vs `real_priority`, `blocked.connect.pid` | who is blocked on whom, for any thread | `daemon/procinfo.c`, `daemon/blame.c` |
| Per-thread CPU-time clocks `ClockId(pid, tid)` | who actually used the CPU while the task waited | `daemon/procinfo.c`, `daemon/sampler.c` |
| Message passing: `name_attach`, `MsgSend`/`MsgReceive`, pulses | waits through servers are visible to the kernel, so blame can follow them | `demo/fsw/bus_server.c`, `daemon/report.c` |
| `SchedSet()` with `SCHED_SPORADIC` and priority boosts | containment without killing or rebooting | `daemon/actuate.c` |
| Kernel tracer in ring mode (`tracelogger`) | always-on black box, frozen per incident | `daemon/report.c` |
| Runmask pinning with `ThreadCtl` | monitor and flight software on separate CPUs | `lib/liborbitrace/orbitrace.c` |
| Process-shared `PTHREAD_PRIO_NONE` mutex | recreates the Pathfinder configuration on purpose | `demo/fsw/fsw_common.c` |
| `mkqnximage`, `qcc` toolchain | builds and boots the target | `scripts/`, `cmake/qnx-x86_64.cmake` |
| NASA core Flight System on QNX 8.0 | Orbitrace watching real flight-software apps | `integrations/cfs/` |

**Proving the actions are safe.** A monitor that changes scheduling on a flight computer must never
make things worse. The real, unmodified `actuate.c` is checked with the **CBMC** model checker
against models of the QNX calls: ten proofs, including that a critical task is never throttled or
boosted, that every action is undone with the thread's original policy, priority and sporadic
budget, and that a response the ground disabled is never taken.

**On the ground.** Python 3, a dependency-free web dashboard (three.js for the 3D view, everything
served locally), an **MCP** server so Claude can answer "why did attitude_ctl miss its deadlines?",
and **OpenTelemetry** export. We also wrote a codelab, *Catch a priority inversion on QNX 8.0 in 30
minutes*, where every command and output was run on the target.

## Challenges we ran into

Each of these taught us something about QNX or about acting on a live system:

- **Message-driven priority undid our fix.** A thread woken by a timer pulse runs at the *pulse's*
  priority, so our first priority change to a pulse-driven task was reverted at its next tick.
  Orbitrace's own follow-up caught it (the task kept missing) and escalated. That is how we found
  it, and why every action now has a follow-up.
- **Is it the software, or the machine?** The QEMU host sometimes stalls both virtual CPUs at once.
  Orbitrace's sampler runs on the *other* CPU; when it was held off for the same time, the miss is
  reported as a platform stall and no flight task is blamed.
- **Normal is not one number.** Our first campaigns had 5 to 8 false alarms each, from host noise
  read as drift. Per-mode and eclipse baselines, plus the "high and still rising for 400 ms" rule,
  brought it to 0 or 1 per campaign, and 0 on the three latest.
- **The model checker found three real bugs** in the containment code: a reorder that could
  *raise* a critical task whose priority had dropped since blame's snapshot, a sporadic budget lost
  on undo, and a rate limit that ignored an escalation at clock zero. All fixed; all ten proofs pass.

## Accomplishments that we're proud of

We measured it the hard way: **blind campaigns**, where a separate program picks the fault, the
moment and the gap at random and writes the answer key to a file Orbitrace never reads.

- **30 of 30** faults diagnosed correctly with **0 false alarms** on the recorded run, across all
  seven fault types. Median time from fault to verdict: 82 to 124 ms for CPU, lock and server
  faults.
- **Every radiation upset (11 of 11)** diagnosed and its task restarted alone, median 198 to 262 ms,
  with no watchdog reset.
- **Containment pays off.** The same 30 blind faults, run once with Orbitrace only advising and
  once with it acting: lost control cycles fell from 929 to 108 (**88% fewer**) and watchdog resets
  from 5 to 0.

![Bar chart: control cycles lost per fault type, advise-only versus containment on, over the same 30 blind faults](https://raw.githubusercontent.com/Gary029/orbitrace/main/docs/submission/gallery/containment.png)

- **Cheap enough to fly:** 491 ns per job for the heartbeat; the monitor uses 2 to 3% of one core.
- Every campaign we ran is published in the repository, including the bad ones.

## What we learned

The QNX kernel already exposes almost everything a root-cause tool needs, live and from user space:
who is blocked on whom, at what priority, and how much CPU each thread really used. Finding the
cause turned out to be the easier half. The hard half is judgement: when the evidence is strong
enough to act, and what the smallest safe action is. Writing those rules down precisely enough for
a model checker to verify them made the code better, and found bugs that testing had not.

## What's next for Orbitrace: live timing forensics for QNX 8.0

- **Real hardware:** a Raspberry Pi 5 first, then flight-like boards.
- **Secure uplink:** authenticated telecommands (CCSDS SDLS).
- **Beyond satellites.** Nothing in the daemon is satellite-specific: it needs two calls per job and
  the QNX kernel. The same wait-chain blame and containment fit a driver-assistance pipeline whose
  camera server stalls, a surgical robot's control loop starved by a logging thread, or a PLC scan
  cycle stuck behind a lock held by a diagnostics task. We want to package liborbitrace for exactly
  those QNX systems.
