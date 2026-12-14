# Orbitrace

**Live timing forensics for satellite flight software on QNX 8.0.**

> When a task is late, the late task usually isn't the problem. Orbitrace finds the one that
> is, and contains it before your satellite reboots.

**[Watch the 2:44 demo video](https://youtu.be/YU9sUSstTk8)**: the Pathfinder bug and a radiation upset, diagnosed and contained live on a QNX 8.0 target, then explained by Claude.

[![Orbitrace demo video on YouTube](https://img.youtube.com/vi/YU9sUSstTk8/maxresdefault.jpg)](https://youtu.be/YU9sUSstTk8)

![Orbitrace ground station replaying a recorded QNX session: the response-time chart of the 100 Hz attitude loop with its deadline, the mission-mode strip and eclipse shading, the alarms panel, the space link, and a finding that names the culprit thread, its wait chain and the action taken](docs/dashboard.png)

![Animated mission view from the same recorded session: Landsat 8 on its real orbit over a real Earth crosses the South Atlantic Anomaly, enters Earth's shadow on battery with the payload off, then the camera eases in as it comes into contact with the Svalbard ground station and packets travel up and down the link; on the right, its pointing error from the real job timings](docs/img/mission-view.gif)

*Top: the ground station watching the QNX target. Bottom: the 3D mission view of the same session, with the South Atlantic Anomaly, eclipse and a ground pass with packets on the link (17 s loop, 2.5× speed).*

QNX Global Hackathon 2026 · Category: **Developer Tooling & Host Tools** · Apache-2.0

## At a glance

| | Result (measured on QNX 8.0, QEMU x86_64) |
| --- | --- |
| **Finds the real culprit** | 30 / 30 blind faults diagnosed, 0 false alarms, in the recorded session ([report](docs/results/campaign-20261231.md)) |
| **Fast** | about 0.1 s from fault to verdict for CPU-hog, lock and server faults (medians 82 to 124 ms) |
| **Contains it, no reboot** | 88% fewer lost control cycles; watchdog resets 5 → 0 ([comparison](docs/results/containment-20261222.md)) |
| **Survives radiation upsets** | 11 / 11 hung or runaway tasks diagnosed and restarted alone, median 198 to 262 ms |
| **Cheap enough to fly** | 491 ns per job for the heartbeat; the monitor uses 2 to 3% of one core |
| **Proven safe to act** | 10 / 10 CBMC model-checking proofs of the containment code pass ([verify/](verify/README.md)) |

## For judges: check it in two minutes

**1. See it work, no QNX needed.** A recorded session from the QNX target (30 faults, all
seven types) plays into the real dashboard. Needs only Python 3:

```sh
git clone https://github.com/Gary029/orbitrace && cd orbitrace/ground
python3 server.py --replay ../docs/replay/orbitrace-session.jsonl.gz
# open http://localhost:8080 (fault buttons are disabled in a replay)
```

Every finding in the replay comes with the incident report Claude (Opus 5.5) wrote for it,
saved next to the recording, so you see real AI reports without credentials of your own.
To have Claude write fresh ones on your machine, sign in first (`ant auth login`, or set
`ANTHROPIC_API_KEY`) and run `python3 ground/record_reports.py docs/replay/orbitrace-session.jsonl.gz`.

**2. Check that it really runs on QNX 8.0.** On the target, while the dashboard is live:

```text
# uname -a
QNX orbitrace 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
# pidin | grep orbitrace
 6578178   1 ata/orbitrace/bin/orbitraced  10r SIGWAITINFO
 6578178   5 ata/orbitrace/bin/orbitraced  58f NANOSLEEP
 6578178   6 ata/orbitrace/bin/orbitraced  59f CONDVAR
 6578178   7 ata/orbitrace/bin/orbitraced  60f NANOSLEEP
 6606876   1 data/orbitrace/bin/mode_mgr   40f NANOSLEEP
 6606877   1 a/orbitrace/bin/attitude_ctl  50f RUNNING
 6815771   1 ata/orbitrace/bin/nav_filter  55f NANOSLEEP
```

Every QNX interface used is listed with the file that uses it in
[QNX technologies used](#qnx-technologies-used-evidence-of-qnx-use); the day-1 probe of all of
them is in [docs/results/2026-12-10-qemu-probe.txt](docs/results/2026-12-10-qemu-probe.txt)
(9 / 9 pass), and every campaign's answer key, verdicts and score are in
[docs/results/](docs/results).

**3. Try the codelab.** [Catch a priority inversion on QNX 8.0 in 30 minutes](docs/codelab/catch-a-priority-inversion.md):
recreate the Mars Pathfinder bug, find it with the kernel's own data, fix it live.

**4. Build and run it live.** [Build and run](#build-and-run): QNX SDP 8.0, a QEMU target,
three terminals.

## Contents

[The problem](#the-problem) · [How it works](#how-it-works) · [One verdict, end to end](#one-verdict-end-to-end) ·
[Results](#results-qnx-80-qemu-x86_64-kvm-2-vcpus) · [The ground station](#the-ground-station) ·
[Inside the target](#inside-the-target) · [Build and run](#build-and-run) ·
[Standards and analysis](#standards-and-analysis-on-board) · [Related work](#related-work) ·
[Honest limits](#honest-limits)

## The problem

In 1997 Mars Pathfinder kept resetting on Mars ([Jones, 1997](https://www.cs.cornell.edu/courses/cs614/1999sp/papers/pathfinder.html)):
a low-priority task held a shared lock, a medium-priority task kept it off the CPU, and the
high-priority bus task missed its deadline. The flight software lead wrote that it took the team
"less than 18 hours" on the lab replica just to make it happen again, and that the cause was a
priority inversion ([Reeves, JPL, 1997](https://www.cs.cornell.edu/courses/cs614/1999sp/papers/pathfinder2.html)).
In orbit, radiation adds faults no lab predicts: on Landsat 7, the vast majority of single event
upsets occurred over the South Atlantic Anomaly ([USGS](https://www.usgs.gov/landsat-missions/single-event-upset)).

Flight software today is still debugged that way. A watchdog tells you *that* the control loop
was late, never *why*; the late task is usually the victim. Orbitrace runs **on the QNX
target** and answers "why" while the system keeps running, then fixes the cause without a
reboot.

## How it works

![Architecture: on a QNX 8.0 target, the flight software runs on CPU 1 and reports each job through shared memory; orbitraced on CPU 0 detects a deadline at risk, follows the wait chain through /proc, contains the culprit with SchedSet and escalates to safe mode if needed. Telemetry and commands travel to the ground station as CCSDS/PUS-C packets during passes](docs/img/architecture.svg)

1. **Detect**: every periodic task reports each job's timing through a two-call heartbeat;
   Orbitrace raises "deadline at risk" *before* a miss (in-flight overrun, slack, CUSUM shift,
   CPU-time drift).
2. **Blame**: it samples the late thread's state through the QNX kernel and **follows the wait
   chain**: blocked in `MsgSend` → to the server's busy thread → blocked on a lock → to the
   lock holder → starved by whichever thread used the CPU. The verdict names the real culprit.
3. **Contain**: the smallest action on the culprit only: a `SCHED_SPORADIC` CPU budget for a
   hog, a priority boost for a starved lock holder, a supervised restart for a stuck server,
   a rate-monotonic reorder when a slow rate group outranks a fast one, or a restart of a
   task stuck mid-job (**hung** or **runaway**, the way a radiation upset leaves one). Every
   action is logged and undone automatically. No reboot.
4. **Escalate**: each action is followed up. If the protected task keeps missing deadlines,
   or the hardware watchdog is about to expire, Orbitrace asks the mission's mode manager for
   **safe mode**, the way a cFS Health & Safety app would; the mode manager decides.
5. **Black box**: the kernel tracer runs in ring mode; each incident freezes the last few
   hundred milliseconds into a `.kev` file next to the verdict.
6. **Store and forward**: on orbit the ground sees the satellite only during passes. Findings
   wait on board in a severity-ranked queue and go down within the pass's byte budget, as
   **CCSDS Space Packets with ECSS PUS-C telemetry** (events TM[5,x], a pass summary as
   housekeeping TM[3,25], CRC-16 checked on the ground). Each pass opens with an on-board
   **summary** of everything since the last one. The ground commands it back the same way:
   **CCSDS telecommands**, held until a pass, checked on board and answered with PUS service 1
   verification reports; containment is a PUS service 19 **event-action table** the ground can
   switch per cause.
7. **Ground station + AI analyst**: a live dashboard, and Claude turning each verdict into a
   plain-English incident report with a suggested fix, on the ground, never in the flight path.

### What it understands

It understands how satellite flight software is actually organised: **rate groups** (100 Hz
control, 10 Hz navigation, 1 Hz housekeeping, background scrubbing), **mission modes** (safe,
nominal, imaging, downlink) with a separate timing baseline per mode so a mode change is not
mistaken for a fault, a **hardware watchdog**, **eclipse** (on battery the payload is off and
the processor slows down to save power: one more baseline per mode, not a fault), **radiation
upsets** that corrupt a task's state, and **platform stalls** (when the whole processor loses
time, no flight task is blamed).

It also runs next to **NASA's core Flight System (cFS)** on QNX 8.0, watching its apps
through cFE's own performance markers ([integrations/cfs](integrations/cfs/README.md)),
estimates each task's **probabilistic worst-case response** live (extreme value theory),
has its containment logic **checked with the CBMC model checker** (critical tasks are never
throttled, a response the ground disabled is never taken, every action is undone, safe mode is never requested twice in 20 s), and the ground station speaks **MCP** (so Claude can answer "why did attitude_ctl miss its
deadlines?") and **OpenTelemetry** (Grafana, Jaeger, any OTLP collector).

### Beyond satellites, and why QNX

Nothing in the daemon is satellite-specific: it needs two calls per job
from each periodic task and the QNX kernel interfaces. The same wait-chain blame and
containment apply to any QNX system with deadlines: an ADAS perception pipeline whose camera
server stalls, a surgical robot's control loop starved by a logging thread, a PLC scan cycle
behind a lock held by a diagnostics task. QNX is what makes it possible live: per-thread CPU
clocks, message passing whose blocked state names the server, `SCHED_SPORADIC` budgets that
contain a thread without killing it, and a scheduler whose priorities mean exactly what they say.

## One verdict, end to end

![A real verdict from the QNX target: attitude_ctl was 77.8 ms late because it was blocked in MsgSend to bus_server, which waited on telemetry_lock held by hk_logger, which was ready but pre-empted by ai_detector using 83% of the CPU. Orbitrace boosted hk_logger from priority 10 to 50 until it released the lock](docs/img/wait-chain.svg)

The same verdict as the target writes it (`/data/orbitrace/verdicts.jsonl`, shortened):

```json
{"incident":1, "late_task":"attitude_ctl", "late_ms":77.75, "deadline_ms":10.0,
 "cause":"priority_inversion", "culprit":"hk_logger", "culprit_prio":10,
 "second":"ai_detector", "second_prio":30, "lock":"telemetry_lock", "blame_ms":70.7,
 "chain":["attitude_ctl is blocked in MsgSend to bus_server",
          "bus_server waits on lock telemetry_lock held by hk_logger",
          "holder hk_logger (prio 10) is READY but starved of CPU",
          "pre-empted by ai_detector (prio 30), 83% of the window"],
 "action":"boosted lock holder hk_logger from prio 10 to 50 until it releases telemetry_lock",
 "blackbox":"incident-1.kev"}
```

## Results (QNX 8.0, QEMU x86_64, KVM, 2 vCPUs)

![Bar chart: control cycles lost per fault type with advise-only versus containment on, over the same 30 blind faults. Pathfinder inversion 398 vs 24, slow server 317 vs 16, AI spike 116 vs 4, star tracker lost 45 vs 3, drift 53 vs 61 (advise only by design)](docs/img/containment.svg)

**Containment cuts lost control cycles by 88% and prevented every watchdog reset.** The same
blind sequence of 30 faults (seed 20261222) ran twice: once with Orbitrace in advise-only
mode (it finds and reports but never acts, so the flight software suffers as if nothing were
watching), once with containment on. For each fault, `campaign` counted `attitude_ctl`'s
jobs from the fault's start to 1 s after its end (400 control cycles); a cycle is lost when
its job missed the 10 ms deadline or never ran.

| Fault | Runs | Cycles lost, advise only | Cycles lost, contained | Reduction | Watchdog resets, advise / contained |
| --- | --- | --- | --- | --- | --- |
| Pathfinder inversion | 5 | 398 | 24 | 94% | 5 / 0 |
| Slow server | 4 | 317 | 16 | 95% | 0 / 0 |
| AI spike | 8 | 116 | 4 | 97% | 0 / 0 |
| Star tracker lost | 9 | 45 | 3 | 93% | 0 / 0 |
| Drift | 4 | 53 | 61 | none (by design: Orbitrace only advises when the critical task itself slows) | 0 / 0 |
| **All** | 30 | **929** | **108** | **88%** | **5 / 0** |

Every advise-only inversion ran long enough for the hardware watchdog to reset the flight
software, so its jobs count as lost rather than late (which is why its worst response looks
small in [containment-20261222.md](docs/results/containment-20261222.md)). Diagnosis in the
two runs: 26/30 contained, 29/30 advise-only; three of the four contained misses were a star
tracker loss while an earlier reorder of `nav_filter` was still protecting `attitude_ctl`.

A first version of this comparison found a flaw in the demo, not in Orbitrace: the simulated
watchdog reset killed `hk_logger` while it held the shared lock and, unlike a real reboot,
left the lock locked, so resets looped (216 of them). The reset now re-creates the lock as a
reboot would; the corrected run is the one above.

**Radiation upsets: 11 of 11 diagnosed and restarted, live, with no watchdog reset.** Seed
20261230 ran 30 blind faults drawn from all seven types, with eclipse cycling on the orbit:
27/30 correct, 0 false alarms, 0 watchdog resets, 0 escalations
([campaign-20261230.md](docs/results/campaign-20261230.md)).

| Fault injected | Correct verdict | Runs correct | Fault start to verdict, median / worst |
| --- | --- | --- | --- |
| Radiation upset, hang (`nav_filter` waits for a frame that never comes) | hung: `nav_filter`, restarted | 5 / 5 | 198 / 211 ms |
| Radiation upset, runaway (`nav_filter`'s job never ends, at prio 55) | runaway: `nav_filter`, restarted (after the reorder protected `attitude_ctl`) | 6 / 6 | 262 / 303 ms |

The three misses were star tracker losses with no harm to find: 0 deadline misses in their
windows, because an earlier reorder of `nav_filter` was still in force (one of them was
reported as a platform stall instead of nothing). The star tracker runs that were caught came
in through `nav_filter`'s own CPU time (self drift) at about 0.6 s, before `attitude_ctl`'s
investigation named it a CPU hog: the same culprit, later than the 0.1 s seen in other seeds.

**Blind diagnosis: 58 of 60 correct with 0 false alarms** over seeds 20261220-21 (about 12
minutes of fault-free running), with all five faults and the mission timeline cycling through
nominal, imaging and downlink modes; the latest build, with the downlink packets and the
worst-case estimate added, scored 26/30 and 29/30 on seed 20261222 (above). `campaign` picks the fault, the moment and the gap at
random and writes the answer key to a file `orbitraced` never reads; `ground/score.py`
compares afterwards. Every campaign we ran is listed below, including the bad ones.

| Fault injected | Correct verdict | Runs correct | Fault start to verdict, median / worst |
| --- | --- | --- | --- |
| AI spike (prio 52 thread bursts 14 ms) | CPU hog: `ai_preproc` | 6 / 6 | 82 / 146 ms |
| Pathfinder inversion (`PTHREAD_PRIO_NONE` lock) | priority inversion: `hk_logger`, pre-empted by `ai_detector` | 20 / 20 | 124 / 348 ms |
| Slow server (stall inside `bus_server`) | slow server: `bus_server` | 10 / 10 | 86 / 97 ms |
| Drift (critical task's own work grows) | self drift: `attitude_ctl` | 12 / 12 | 948 / 1287 ms |
| Star tracker lost (`nav_filter` 25 ms search) | CPU hog `nav_filter` with the rate-monotonic fix, or self drift `nav_filter` | 10 / 12 | 564 / 1092 ms |

Seeds 20261220 (28/30) and 20261221 (30/30). Latency includes the fault taking effect (the
next burst, wake-up or request) and the 70% risk threshold. Drift must be confirmed as still
rising for 400 ms before it is called drift, which is why it takes about a second.

**Escalation, observed in seed 20261221.** A Pathfinder inversion pushed `attitude_ctl` 297 ms
late. Orbitrace boosted the lock holder and, seeing 302 ms without a watchdog kick out of
400 ms, asked the mode manager for safe mode. The watchdog never fired.

**Both misses** are a star tracker loss within 30 s of an earlier one. The first reorder of
`nav_filter` was still in force, so `attitude_ctl` was not hurt, and `nav_filter` still met its
own 100 ms deadline: Orbitrace reported nothing. Arguably right, but it is a miss by the key.

<details>
<summary><b>Every campaign we ran (17 seeds, including the bad ones), how verdicts are matched, and what each taught us</b></summary>

| Seed | Build | Correct | False alarms | Report |
| --- | --- | --- | --- | --- |
| 20261231 | current build, recorded as the replay session; all seven faults, containment on, 0 watchdog resets | 30 / 30 | 0 | [campaign-20261231.md](docs/results/campaign-20261231.md) |
| 20261230 | radiation upsets, telecommands, eclipse; all seven faults, containment on, 0 watchdog resets | 27 / 30 | 0 | [campaign-20261230.md](docs/results/campaign-20261230.md) |
| 20261213 (rerun) | with the three CBMC fixes; containment on, 0 watchdog resets, 0 escalations. Both misses are nav-search faults injected while an earlier reorder of `nav_filter` was still in force (0 deadline misses in their windows) | 28 / 30 | 0 | [campaign-20261213-fixed.md](docs/results/campaign-20261213-fixed.md) |
| 20261222 | final + CCSDS packets, pass summary, worst-case estimate; containment on | 26 / 30 | 1 | [campaign-20261222-contain.md](docs/results/campaign-20261222-contain.md) |
| 20261222 | same, advise only | 29 / 30 | 0 | [campaign-20261222-advise.md](docs/results/campaign-20261222-advise.md) |
| 20261221 | final | 30 / 30 | 0 | [campaign-20261221.md](docs/results/campaign-20261221.md) |
| 20261220 | final | 28 / 30 | 0 | [campaign-20261220.md](docs/results/campaign-20261220.md) |
| 20261219 | modes, rate groups, downlink; before two drift and clock fixes | 27 / 30 | 1 | [campaign-20261219.md](docs/results/campaign-20261219.md) |
| 20261218 | same | 29 / 30 | 0 | [campaign-20261218.md](docs/results/campaign-20261218.md) |
| 20261217 | modes and rate groups added | 29 / 30 | 1 | [campaign-20261217.md](docs/results/campaign-20261217.md) |
| 20261216 | drift must keep rising (first version) | 26 / 30 | 3 | [campaign-20261216.md](docs/results/campaign-20261216.md) |
| 20261215 | per-thread schedule streaming | 30 / 30 | 5 | [campaign-20261215.md](docs/results/campaign-20261215.md) |
| 20261214 | same, stricter drift threshold (reverted) | 28 / 30 | 4 | [campaign-20261214.md](docs/results/campaign-20261214.md) |
| 20261213 | before schedule streaming | 30 / 30 | 1 | [campaign-20261213.md](docs/results/campaign-20261213.md) |
| 20261212 | before the late-start fix | 25 / 30 | 1 | [campaign-20261212.md](docs/results/campaign-20261212.md) |
| 20261211 | before the CUSUM reset | 28 / 30 | 1 | [campaign-20261211.md](docs/results/campaign-20261211.md) |
| 20261210 | first build | 30 / 30 | 0 | [campaign-20261210.md](docs/results/campaign-20261210.md) |

**How a verdict is matched to a fault.** A verdict belongs to a run when its evidence window
(from the risk being raised to the verdict, about 80 ms of samples) overlaps the fault window
(start to end + 1 s). We first matched on the detection instant alone; that miscounted
investigations that began on a VM timing bump just before a fault and then sampled the fault.
All twelve seeds above are scored with the same rule; it moved some up (20261215: 27 to 30)
and one down (20261216: 29 to 26). [`tools/clkskew`](tools/clkskew.c) ruled out the other
suspect: the two CPUs' clocks agree to 0.02 ms.

What the campaigns taught us, each fixed in the build:
- a CUSUM detector that never reset and rate-limited real faults;
- a demo task that hid late starts by skipping to the newest release, and an Orbitrace
  blind spot for jobs held off the CPU before they start (now "job not started 70% into its
  deadline");
- host noise on the QEMU guest read as drift (5 to 8 false alarms per campaign): drift must
  now stay above 1.3 times baseline for 400 ms *and keep rising*;
- one dedupe memory shared by all tasks, so findings on two tasks defeated it;
- an unsigned wrap when the monitor on CPU 0 read the clock a few microseconds "before" a job
  stamped its start on CPU 1;
- a priority reorder undone at every tick by message-driven priority (see QNX features).

</details>

Answer keys, verdicts, escalations and reports for every seed are in `docs/results/`.

| Measurement | Result | How |
| --- | --- | --- |
| Heartbeat, `ot_job_begin` + `ot_job_end` | 491 ns per job | `tools/otbench`, 1 000 000 iterations |
| Lock registry overhead | +27 ns per lock/unlock (25 to 52 ns) | `tools/otbench` |
| Monitor CPU | 2.1% and 3.0% of one core over the two final campaigns (354 s and 361 s, 33 and 36 incidents), with schedule streaming; it runs on CPU 0, the flight software on CPU 1 | `orbictl status`, process CPU-time clock |
| Clock agreement between CPUs | CPU 1 minus CPU 0: -0.019 ms mean over 50 samples, idle | `tools/clkskew` |
| Every QNX mechanism used | 9 / 9 probe checks pass | [docs/results/2026-12-10-qemu-probe.txt](docs/results/2026-12-10-qemu-probe.txt) |
| Codelab program | 75 deadline misses in 683 jobs with `PTHREAD_PRIO_NONE`; 14 in 784 with the holder boosted live by `whoblocks`; 0 in 811 with `PTHREAD_PRIO_INHERIT` | `docs/codelab/inversion.c`, `docs/codelab/whoblocks.c` |

### The ground station

Figure 3, the mission view at the top of this page, puts the same telemetry in space: Landsat 8
on its real orbit (SGP4 from published elements) over a real Earth lit by the real Sun, the
eclipse arc from Earth's shadow, the South Atlantic Anomaly where radiation upsets are most
likely, a red marker when one is diagnosed, and packets on the Svalbard link during each pass.

The dashboard draws the live system the way real-time papers draw a schedule: one lane per
flight thread, built from each thread's CPU-time clock (`ClockId(pid, tid)`) sampled every 2 ms,
with the critical task's releases and missed deadlines marked, the culprit's lane flagged, and
its current priority shown, including boosts and sporadic caps that Orbitrace applied.
Freeze, or "Show in Figure 1" on a finding, holds the last 250 ms around the moment of detection
and draws that finding's wait chain lane to lane. Each finding leads with the culprit, then the
wait chain, the action taken, and an incident report. The page loads nothing from the network;
its typeface, TeX Gyre Heros (GUST Font License), is served by the ground station itself.

Alarms work as in a control centre: a finding whose task missed its deadline is a **warning**,
one only at risk a **caution**, an escalation to safe mode a warning. The master alarm in the top
bar counts what is unacknowledged and acknowledging silences it (the Shuttle's master-alarm
pattern) while the finding stays in the feed. Optional tones, a spoken line per alarm ("Finding
12, warning. attitude control late, priority inversion, culprit housekeeping logger, boosted"),
desktop notifications when the tab is in the background, shelving a cause for 10 minutes
(ISA-18.2), and the alarm rate per hour. The page opens in a dark **control-room** theme; the
original ink-on-paper **report style** is one click away (`?theme=light`).

## Inside the target

On the target, the demo flight software runs on CPU 1 and the monitor on CPU 0:

- **Flight software (CPU 1), in rate groups like a cFS schedule:**

  | Process | Rate | Prio | Role |
  | --- | --- | --- | --- |
  | `attitude_ctl` | 100 Hz | 50 FIFO | control loop, critical; kicks the watchdog; 1.0 to 2.4 ms per job by mode |
  | `nav_filter` | 10 Hz | 55 FIFO | navigation filter, critical; ranked *above* the 100 Hz loop, a rate-monotonic mistake that only shows when the star tracker loses lock |
  | `bus_server` | on request | 48 FIFO | `MsgSend` server for the telemetry store, guarded by `telemetry_lock` (`PTHREAD_PRIO_NONE`) |
  | `mode_mgr` | 50 Hz | 40 FIFO | mission modes: nominal 30 s, imaging 12 s, nominal 20 s, downlink 12 s; commands safe mode |
  | `telemetry_replay` | 10 Hz | 35 RR | feeds telemetry into the store |
  | `ai_detector` | continuous | 30 RR (+52) | payload anomaly model; off in safe mode |
  | `hk_logger` | 1 Hz | 10 RR | housekeeping, shares `telemetry_lock` |
  | `mem_scrub` | 50 Hz | 5 RR | EDAC memory scrub, background |

  `fsw_launch` starts them, restarts any that dies, and plays the hardware watchdog: no kick
  from `attitude_ctl` for 400 ms resets the flight software.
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
| Daemon | [`daemon/`](daemon) | `sampler.c` detect, per-mode baselines, watchdog, platform stalls, worst-case estimate · `blame.c` wait-chain walk, rate-monotonic check · `actuate.c` contain and escalate · `report.c` black box, schedulability, UDP, command channel · `downlink.c` store and forward, CCSDS/PUS, pass summary |
| cFS integration | [`integrations/cfs`](integrations/cfs/README.md) | NASA cFS on QNX 8.0 with Orbitrace hooks in cFE perf markers and OSAL mutexes |
| Demo flight software | [`demo/fsw`](demo/fsw) | 8 processes in 3 rate groups + `fsw_launch` supervisor and watchdog + `fsw_inject` |
| Tools | [`tools/`](tools) | `orbictl` (QNX named channel), `campaign` (blind fault campaign), `otbench` (library cost), `thrcpu` (one thread's CPU share) |
| Ground | [`ground/`](ground) | `server.py` dashboard, record and replay · `analyst.py` Claude incident reports · `mcp_server.py` MCP · `otel.py` OpenTelemetry · `ccsds.py` packet decoding · `score.py`, `compare.py` campaign scoring |
| Probe | [`probe/`](probe) | day-1 check of every QNX mechanism used |
| Codelab | [`docs/codelab`](docs/codelab/catch-a-priority-inversion.md) | "Catch a priority inversion on QNX 8.0 in 30 minutes" |

### QNX technologies used (evidence of QNX use)

| QNX feature | Where | Why it matters |
| --- | --- | --- |
| `devctl(DCMD_PROC_TIDSTATUS)` thread state, `priority` vs `real_priority`, `blocked.connect.pid` | [`daemon/procinfo.c`](daemon/procinfo.c), [`daemon/blame.c`](daemon/blame.c) | Who is blocked on whom, for any thread, from user space |
| Per-thread CPU-time clocks `ClockId(pid, tid)` | [`daemon/procinfo.c`](daemon/procinfo.c) | CPU used by every thread during the late window |
| Message passing: `name_attach`, `MsgSend`/`MsgReceive`, pulses with priority | [`demo/fsw/bus_server.c`](demo/fsw/bus_server.c), [`demo/fsw/attitude_ctl.c`](demo/fsw/attitude_ctl.c), [`tools/orbictl.c`](tools/orbictl.c) | Waits through servers are kernel-visible, so blame can follow them |
| Message-driven priority | [`demo/fsw/nav_filter.c`](demo/fsw/nav_filter.c) | Learned the hard way: a thread woken by a timer pulse runs at the *pulse's* priority, so a `SchedSet` reorder of a pulse-driven thread is undone at its next tick. Orbitrace's follow-up caught it (the task kept missing) and escalated |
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
`/data/orbitrace/bin/fsw_inject <ai-spike|inversion|slow-server|drift|nav-search|seu-hang|seu-runaway>`;
check with `/data/orbitrace/bin/orbictl status`. Reproduce the results table:
`bash scripts/bench.sh 30`. The containment comparison: run `campaign 30 <seed>` once after
`target-run.sh start <ground_ip> -a` (advise only) and once after a plain `start`, then
`python3 ground/compare.py answers-advise.csv answers-contain.csv`.

Ground station options: `--record FILE.jsonl.gz` saves a session, `--replay FILE.jsonl.gz`
plays one with no target, `--otlp http://localhost:4318` also exports OpenTelemetry.

### Ask Claude about the system (MCP)

[`ground/mcp_server.py`](ground/mcp_server.py) is a read-only Model Context Protocol server
(standard library only). In this repo Claude Code picks it up from [`.mcp.json`](.mcp.json);
elsewhere: `claude mcp add orbitrace -- python3 /path/to/orbitrace/ground/mcp_server.py`. Tools:
`get_status`, `list_findings`, `get_finding` (with the wait chain and the containment rule),
`get_pass_summaries`, `get_escalations`, `get_campaign_results`, `explain_cause`. It cannot
inject faults or change containment: a person stays in charge of the target.

### Standards and analysis on board

- **CCSDS Space Packets, ECSS PUS-C** ([`daemon/downlink.c`](daemon/downlink.c),
  [`ground/ccsds.py`](ground/ccsds.py)): APID 200, sequence counts, PUS-C TM secondary header
  with CUC time, CRC-16-CCITT checked on the ground. Findings are TM[5,2] (at risk) or TM[5,3]
  (missed), escalations TM[5,4], the pass summary TM[3,25]. Event data rides as compact JSON
  after the event or structure ID instead of a mission database's binary encoding.
- **Telecommands, PUS-C** ([`daemon/telecmd.c`](daemon/telecmd.c), `ccsds.encode_tc`): CCSDS TC
  packets (APID 200, PUS-C TC header with acknowledgement flags, CRC-16) wait in a ground
  command stack until the satellite is in a pass. On board each is checked (length, CRC, APID,
  service) and answered with ST[1] reports: TM[1,1] accepted, TM[1,3] started, TM[1,7]
  completed, or TM[1,2]/TM[1,8] with a failure code (the dashboard's "corrupted command" shows
  a CRC rejection). Supported: TC[17,1] are-you-alive, TC[19,4]/[19,5] enable/disable one
  event-action (the response to one cause), TC[19,6] status report TM[19,7], TC[19,8]/[19,9]
  containment on/off, TC[8,1] undo all actions, TC[9,1] TM[9,2] time reports, which the ground
  fits against its own clock (offset, residual, drift).
- **Radiation upsets** (`seu-hang`, `seu-runaway`): a flipped bit in `nav_filter`'s state makes
  it wait for a frame that never comes, or never finish a job. A task inside one job for over
  10 times its normal response is *hung* (almost no CPU, no wait chain to another thread) or
  *runaway* (most of the CPU); Orbitrace restarts that task alone, before the hardware watchdog
  would reboot the whole computer. A runaway first starves the 100 Hz loop: the reorder
  protects it, then the runaway itself is diagnosed and restarted.
- **Eclipse power state** (`mode_mgr`, `ot_power_set`, `ot_orbit_define`): the flight software
  runs an on-board orbit clock and publishes eclipse through liborbitrace; Orbitrace keeps one
  baseline per mission mode and power state (`attitude_ctl` 2.4 ms imaging in sunlight, 3.0 ms
  in eclipse) and centres its ground passes on the orbit, so Figure 3, the passes and the
  shadow agree.
- **Probabilistic worst-case response** ([`daemon/sampler.c`](daemon/sampler.c), `task_pwcet`):
  maxima of blocks of 50 response times, fitted live with a Gumbel distribution (method of
  moments), give the response exceeded once in 10^9 jobs and the per-job deadline-miss
  probability, per task and per mission mode (Table 1). Measurement-based: it assumes the
  samples are independent and identically distributed, which a certification-grade analysis
  must test; this one does not.
- **OpenTelemetry** ([`ground/otel.py`](ground/otel.py)): findings as traces (the wait chain
  as span events), escalations as ERROR logs, misses, p95 and the worst-case estimate as
  metrics, over OTLP/HTTP JSON. Checked against a local receiver, not yet against a real
  collector.
- **Formal verification with CBMC** ([`verify/`](verify/README.md)): the real, unmodified
  `daemon/actuate.c` is compiled against models of the QNX calls and checked by bounded model
  checking. Proven within the stated bounds: a critical task is never throttled or boosted, and is
  killed only to restart that same task when an upset leaves it hung or runaway, and a rate-monotonic reorder only ever lowers it; advise-only mode changes nothing;
  the action tables are memory-safe after any history; every action is undone with the
  thread's original policy, priority and sporadic budget; safe mode is requested at most once
  per 20 s; a response the ground disabled with PUS ST[19] is never taken. The first run found three real gaps (a reorder that could *raise* a critical
  thread whose priority had dropped since blame's snapshot, a sporadic budget lost on undo, and
  a rate limit that ignored an escalation at clock 0); all three are fixed and all ten proofs
  now pass (`bash verify/run.sh`, under two hours).

**AI incident reports** use Claude Opus 5.5 through the Anthropic Python SDK
(`pip install anthropic`, then `ant auth login` or `ANTHROPIC_API_KEY`). Without credentials
the dashboard uses a fixed template, so nothing depends on the network. The results above were
recorded with the template; the Claude path needs credentials on the ground machine.

## Related work

Every building block here is published or shipping: deadline supervision (AUTOSAR Watchdog
Manager, NASA Copilot and R2U2), wait-chain and critical-path analysis from kernel traces
(Giraldeau & Dagenais, Trace Compass, `rtla timerlat`), sporadic servers (Sprunt, Sha &
Lehoczky), restart managers (QNX HAM) and hierarchical FDIR (cFS Health & Safety, F´ Health,
ESA SAVOIR). What Orbitrace adds is the closed loop, live on a QNX 8.0 target: classify the
root cause by following message-passing and lock chains, pick the containment that fits that
cause, follow it up, and escalate. Detection tools report; restart tools act on symptoms; trace
tools explain offline. Sources and the comparison, with what we could not verify marked as
such: [docs/prior-art.md](docs/prior-art.md).

## Honest limits

- Measured on QEMU with KVM, not flight hardware; detection thresholds are relative to each
  task's learned baseline, so they adapt, but absolute numbers will differ on a real board.
- The five demo faults are injected by us; the blind campaign hides which one and when. The
  campaigns are self-run on synthetic faults: 58/60 has a 95% Wilson interval of about 89 to 99%.
- Figure 3 shows Landsat 8 (NASA's public-domain model and its published orbit) standing in
  for the demo's satellite; the flight software is not Landsat's. Orbit time runs about 66
  times faster so one revolution fits one pass cycle. The pointing comes from a two-axis
  rigid-body model fed with the real job timings, with a disturbance far larger than a real
  satellite's so timing effects are visible: it is illustrative, not a prediction.
  Imagery, model and libraries are credited in
  [ground/static/space/CREDITS.md](ground/static/space/CREDITS.md).
- The demo flight software models a satellite's rate groups, modes and watchdog; it is not
  real flight code. The mission timeline and the ground passes are compressed (modes last
  12 to 30 s, a 25 s pass every 90 s at 9.6 kbit/s) so a 6-minute campaign exercises them.
- In seed 20261217, capping `ai_preproc` did not stop `attitude_ctl`'s misses within a second
  and Orbitrace escalated to safe mode, though the cap had applied. We later saw the same
  pattern while the whole VM was stalling, and now believe the misses were the platform's;
  the follow-up no longer escalates when the machine stalled during its window. That build
  could not tell, so this explanation is likely, not proven.
- Wait chains are followed through message passing and through locks that use the
  liborbitrace wrappers (semaphores and `PTHREAD_PRIO_NONE` mutexes have no kernel-visible
  owner). Kernel-only waits (interrupts, page faults) are reported as "unknown".
- The CBMC proofs cover `daemon/actuate.c` only, single-threaded, within bounds (up to 4
  calls, or one call from an arbitrary state), and against our models of the QNX calls, not
  the real kernel.
- Telecommands carry no authentication: a flight uplink would add CCSDS SDLS (authentication
  and encryption) under the same packets. The radiation upsets are injected in software, and
  the eclipse window is a fixed share of the compressed orbit (from Landsat 8's December beta
  angle), not computed on board from an ephemeris.
- The black box needs `tracelogger` on the image (present in `mkqnximage` images).
- cFS ran next to Orbitrace and was monitored, but no fault was injected into cFS yet, and
  cFS's default priorities (183 to 253) sit above Orbitrace's own threads (58 to 60): a flight
  integration must put the monitor above what it watches.

## Licence

Apache-2.0, see [LICENSE](LICENSE). Built for the QNX Global Hackathon 2026 with an AI coding
assistant (Claude Code); design decisions, testing and responsibility are the author's.
