# Bounded model checking of `daemon/actuate.c` (CBMC)

This folder checks safety properties of Orbitrace's containment logic (`actuate()`,
`undo_all()`, `escalate()` and the follow-up check in `daemon/actuate.c`) with the CBMC
bounded model checker.

**Read this first.** Bounded model checking proves a property only up to the stated bounds
(number of calls, unrolling depth, the size of the modelled thread set), and only against
the stub models of QNX and of the rest of the daemon written here. It says nothing about
the real QNX kernel, about code outside `actuate.c`, or about concurrency.

**History.** The first run found three failing properties (P1d, P4c, P5). All three were
fixed in `daemon/actuate.c` and every proof now passes; each section below keeps the original
counterexample and names the fix. A PASS means that
no counterexample exists within these bounds and models. It does not mean the code is
correct in general.

## Tool

* CBMC **5.12 (cbmc-5.12)**, the Ubuntu 22.04 package (`apt-get install cbmc`), with gcc 11.4
  as the preprocessor, run in WSL Ubuntu-22.04.
* Rerun: `bash verify/run.sh` (or `bash verify/run.sh P3` to run only the proofs whose names
  contain `P3`). It installs nothing. A full run takes about an hour (proofs run one at a
  time) and needs up to about 4 GB of RAM per proof. Logs go to `verify/results/<proof>.log`.

## What is verified, and how

`model.c` defines the environment and then does `#include "../daemon/actuate.c"`. The real
source file is compiled **unmodified**. Every function in it is compiled. `undo_main()` is
never called, because it is an infinite loop around `nanosleep`, so its expiry and
lock-released undo criteria are **not** verified. The static helpers (`check_follow_ups`,
`slot_for`, `is_critical`, `restore`, ...) are reachable from the harnesses because the `.c`
file is included.

The `-I stubs` headers replace the QNX and libc headers that `actuate.c` includes:

| Stub | Model (and therefore an assumption) |
|---|---|
| `SchedSet(pid,tid,policy,param)` | Fails nondeterministically (errno ESRCH or EPERM). Otherwise it sets the thread's modelled policy, priority and sporadic budget exactly as asked. Every call is logged together with the thread's state before the call. |
| `kill(pid,sig)` | Succeeds or fails nondeterministically. Every call is logged. |
| `SchedGet(pid,tid,param)` | Fails nondeterministically. Otherwise it returns the thread's modelled policy and fills its priority and sporadic budget. |
| `thr_status()` (procinfo.c) | Fails nondeterministically. Otherwise it reports the thread's modelled policy and priority (`real_prio` = the priority last set). This assumes that QNX reports the priority SchedSet set, with no sporadic low-priority drop and no inherited boost. |
| `ot_now_ns()` | Nondeterministic and non-decreasing, never wraps (CLOCK_MONOTONIC). |
| `g`, `g.shm` | `g` is a real global. The shm region is a malloc'd object with arbitrary contents, constrained only as follows: task `active` ∈ {0,1,2}, task `pid` ∈ 0..3, `critical` ∈ {0,1}, `mode` and `safe_mode` < 8. |
| verdicts | Arbitrary contents with `cause` ∈ valid causes, `culprit_pid` ∈ −1..3, `culprit_tid` ∈ 1..2, priorities 1..255, and **`task` ∈ 0..15**. `actuate.c` does not check `task`; it relies on blame.c. |
| pthread mutexes | Single-threaded. `lock` asserts the mutex is not already held (a self-deadlock check). `__atomic_add_fetch` is a plain add. |
| `snprintf` | Copies the literal prefix of the format (up to the first `%`, at most 12 chars) and NUL-terminates within `n`. This keeps `actuate()`'s `strncmp(v->action, "capped"/"boosted"/"restarted"/"reordered")` decisions exact. **Formatted arguments are not modelled, so the safety of `%s`/`%.80s` reads is not checked.** `printf`/`fflush` do nothing. |
| `strcmp` | Returns an arbitrary result. It is only used to match `v->lock` to a lock index that only `undo_main` reads. |
| `memset` | A replacement; see "Tool issue" below. |
| `report_escalation`, `ot_set_prio`, `nanosleep` | No-ops. |

Thread domain: pids 1..3 × tids 1..2 (6 threads). That is enough for critical and
non-critical tasks to share a pid, and for several verdicts to hit the same thread. A task is
"registered critical" when `active == 1 && critical`, which is the same definition
`is_critical()` uses (`active == 2` means registration is in progress).

### Tool issue found and worked around

CBMC 5.12's built-in `memset` model zeroed the **whole enclosing object** when it was called
on a struct member through a pointer. `memset(&a->orig, 0, ...)` in `save_sched()` also
cleared `a->pid` and `a->tid`, which produced a spurious P1 counterexample (SchedSet on pid 0).
`model.c` therefore defines its own `memset`. It does a typed zero store for the two shapes
`actuate.c` uses (a whole `action_t`, a whole `struct sched_param`) and a byte loop for
anything else. That byte loop is unreachable here.

## Bounds

All proofs use `--unwinding-assertions`. Every loop is therefore proven to be fully unrolled
within the bound; a too-small `--unwind` fails visibly (checked: `--unwind 3` fails).
`--unwind 17` covers the 16-entry task and action tables. P3 uses `--unwind 33` for the
32-entry stall ring. K is the number of top-level calls in a harness.

## Properties and results

The results and times below come from one sequential `run.sh` run on the fixed code
(wall-clock, on a 16-core machine; about 107 minutes in total). Every result matched the
expected column.

| Proof | Harness / flags | Bound | Result | Time | First run (before the fixes) |
|---|---|---|---|---|---|
| P1-raw | `p1_critical.c` | K=1 call from an arbitrary action table (inductive) | PASS | 432 s | FAIL (P1d) |
| P1-blame | `-DM_BLAME_CONTRACT` | same | PASS | 421 s | FAIL (P1d) |
| P1-fresh | `-DM_BLAME_CONTRACT -DM_BLAME_FRESH` | same | PASS | 527 s | PASS |
| P2 | `p2_advise.c` + memory checks | K=4 from an arbitrary table | PASS | 332 s | PASS |
| P3 | `p3_tables.c` + `--bounds-check --pointer-check --signed-overflow-check --div-by-zero-check` | 1 step of any kind from an arbitrary table (inductive) | PASS | 1087 s | PASS |
| P4-call | `p4_undo.c` + memory checks | K=3 from an empty table, then `undo_all` | PASS | 2616 s | PASS |
| P4-state | `-DM_RESTORE_OK -DK=2` | K=2 from an empty table, then `undo_all` | PASS | 759 s | FAIL (P4c) |
| P5 | `p5_escalate.c` + memory checks | K=4 calls | PASS | 10 s | FAIL |
| P5-clock>0 | `-DM_CLOCK_POSITIVE` | K=4 calls | PASS | 11 s | PASS |
| P6 | `p6_eventaction.c` | K=1 call from an arbitrary table and event-action table (inductive) | PASS | 218 s | (new) |

In every run, the model's own checks (mutex not double-locked, event log large enough) and
the memset preconditions also hold.

### P1: critical tasks are never contained (`p1_critical.c`)

The harness starts from an **arbitrary** action and follow-up table: any held actions on
modelled threads, with one action per thread, and any timestamps. Every check is about a
single `actuate()` call, so one call from an arbitrary table (K=1) covers every call of any
sequence; the reachable tables are a subset of the arbitrary ones. Two runs with K=2 also
gave the same P1d failure (9 and 29 min); K=2 with the P1-fresh assumptions did not finish
in 50 min. The harness
logs every SchedSet and kill that `actuate()` makes on a thread whose pid belongs to a
registered-critical task, and checks:

* **P1a: holds.** A critical task's process is killed only to restart that same task when it
  is stuck mid-job (verdict cause `hung` or `runaway`, culprit pid equal to the late task's
  pid). That self-restart, added for radiation upsets, is the one kill a critical task can
  receive; a critical task is never killed to make room for another task.
* **P1b: holds.** The only SchedSet on a critical thread comes from the rate-monotonic
  reorder (`cause == CAUSE_CPU_HOG && rm_fix`). A critical thread is never given a 1 ms /
  10 ms SCHED_SPORADIC budget and never gets the SCHED_FIFO priority-inheritance boost.
* **P1c: holds.** The reorder keeps the thread's current policy.
* **P1d: failed on the first run, now holds.** The reorder did **not** always lower the priority. `actuate()` sets
  `v->rm_prio` unconditionally. It never compares that value with the priority it has just
  read through `thr_status()` (saved in `a->orig`).
  * Without any assumption on `rm_prio` (P1-raw), this is trivially reachable.
  * With blame.c's real contract (P1-blame): `rm_check()` sets `rm_fix` only if
    `culprit_prio > victim_prio`, with `rm_prio = max(victim_prio − 5, 1)`, so
    `rm_prio < culprit_prio`. It still fails, because `culprit_prio` comes from blame's
    snapshot and the live priority can differ.
  * **Counterexample (K=1):** the culprit (pid 1, tid 2) belongs to a critical task. Its
    live priority is 64, but its snapshot priority was 187 and `rm_prio` is 66.
    `actuate()` calls `SchedSet(1, 2, <its policy>, prio 66)`, which **raises** a critical
    thread from 64 to 66.
  * This is reachable whenever the culprit's priority drops between the blame snapshot and
    actuation, for example when the snapshot caught an inherited (priority-inheritance)
    boost, or when the thread lowered its own priority.
  * With the extra assumption that the priority has not changed since the snapshot
    (P1-fresh), P1a–P1d all hold.
  * **Fix:** `actuate()` now reorders only when `v->rm_prio < a->orig.sched_priority` (the
    live priority it just read); otherwise it reports "advise only (already at prio N)". P1-raw,
    with no assumption on `rm_prio` at all, now passes too.

### P2: advise-only mode changes nothing (`p2_advise.c`): PASS

With `g.advise_only = 1`, any mix of up to 4 `actuate()` (any verdict) and `escalate()`
(any mode state and time) calls, starting from arbitrary tables, makes no SchedSet call, no
kill call, and no bump of `shm->mode.request_seq`. `escalate()` still updates its own
counters and rate limiter, which are not system changes.

### P3: table memory safety and one action per thread (`p3_tables.c`): PASS

The harness starts from **arbitrary** contents:

* `acts[]`, assuming only the one-action-per-thread invariant;
* `follows[]`, with any used flags, times and miss baselines;
* any `g.nstall`, including negative values or values above 32;
* any rate-limiter timestamps.

It then runs one step of `actuate()` (any verdict), `undo_all()`,
`check_follow_ups(now)` (under `act_lock`, as `undo_main` calls it) or `escalate()`. The
following are checked and hold:

* No out-of-bounds access and no invalid pointer access in the action table, the follow-up
  table, the stall ring, `g.tasks[]` or the shm tables.
* No signed overflow and no division by zero.
* Both mutexes are released after the step.
* The one-action-per-thread invariant still holds.

Because the start state is arbitrary, this is an inductive argument. These properties hold
after every step of any sequence of these calls, not only within a bound. That conclusion
still rests on two conditions:

* the stubs above;
* `v->task` being in 0..15, which `actuate.c` does not check itself (`actuate()` and
  `check_follow_ups()` index `g.tasks[v->task]` without a check).

`undo_main` only clears slots, so it cannot break the invariant, but it was not run.

### P4: every applied action is undone (`p4_undo.c`)

The harness starts from an empty table and runs K steps of `actuate()` or `undo_all()`,
followed by a final `undo_all()`. For each modelled thread whose scheduling `actuate()`
changed successfully, it remembers the state the thread had before the first change.

* **P4a (call level): PASS** (K=3). `undo_all()` calls SchedSet on every changed thread
  with exactly the saved original policy and priority, and no restore call uses other values.
* **P4b (state level): PASS** (K=2, assuming the restore SchedSet succeeds). Every thread
  ends with its original policy and priority.
* **P4c: failed on the first run, now holds.** A thread whose original policy was
  SCHED_SPORADIC did not get its sporadic budget back. `save_sched()` saves only `real_prio` and the policy, and zeroes
  the rest of `orig`. `restore()` therefore calls `SchedSet(..., SCHED_SPORADIC, ...)` with
  a zero budget and a zero replenishment period. In the model this loses the thread's
  original budget. Whether real QNX rejects such a call (EINVAL) or accepts it is outside
  the model. If QNX rejects it, `restore()` logs the failure and frees the slot, and the
  thread stays contained.
  * The same zeroing applies when the rate-monotonic reorder is applied to a thread that is
    already SCHED_SPORADIC.
  * Threads that start out SCHED_SPORADIC are probably rare in practice.
  * **Fix:** for a SCHED_SPORADIC thread, `save_sched()` now reads the full parameters with
    `SchedGet()` (budget, replenishment period, low priority, max replenishments), and does
    not act on the thread at all if they cannot be read.

Also visible in the code, but not a property failure here: when the restore SchedSet fails
with an errno other than ESRCH, `restore()` frees the slot anyway and nothing retries.
P4a counts the attempt; P4b needs `-DM_RESTORE_OK`. `kill()` (slow_server) is not undone by
design; the supervisor restarts the process.

### P5: at most one safe-mode request per ESCALATE_GAP (`p5_escalate.c`)

The harness makes K=4 `escalate()` calls at nondeterministic, non-decreasing times. The mode
state and the advise-only flag change arbitrarily between calls. A "request" is a bump of
`request_seq`.

* **At most one request per call: PASS.**
* **Requests are at least 20 s apart: failed on the first run for one edge case, now holds.** `last_escalation_ns == 0`
  doubles as "never escalated". If an escalation happens when `ot_now_ns()` returns 0, the
  next call is not rate-limited.
  * **Counterexample:** a request at t = 0, then another at t = 11.41 s.
  * On a real system, CLOCK_MONOTONIC is far from 0 by the time orbitraced runs, so this is
    practically unreachable.
* **Fix:** a separate `escalated_before` flag replaces the "0 means never" convention. Both
  P5 and P5-clock>0 pass.

Not covered by a proof: `escalate()` is called both from the sampler thread (watchdog) and
from the undo thread (via `check_follow_ups`). It took no lock, so two concurrent calls could
both have passed the gap check. It now does the check and the update under its own mutex.
The single-threaded model cannot prove the race is gone; it shows only that the lock is
always released.

### P6: a response the ground disabled is not taken (`p6_eventaction.c`): PASS

The ground can disable the automatic response to each cause with PUS TC[19,5] (ST[19]
event-action). The harness starts from arbitrary action tables and an arbitrary event-action
table and makes one `actuate()` call with any verdict. If the response to that verdict's cause
is disabled, `actuate()` makes no SchedSet and no kill; it only reports "advise only". K=1 from
an arbitrary table covers every call of any sequence.

## Not verified

* Concurrency: all threads, locks and atomics are modelled single-threaded.
* `undo_main()`: its expiry and lock-released criteria are not verified.
* `printf`/`snprintf` argument formatting.
* Behaviour for threads outside the 3×2 modelled set; the logic does not depend on the
  particular pid values.
* Sequences longer than the stated K for P2, P4 and P5. P1 and P3 check single calls from
  arbitrary tables, which covers any history for those calls.
* Anything about blame.c beyond the `rm_prio` contract, and anything about the real QNX
  kernel.

## Files

* `stubs/`: QNX and libc header shadows (`sched.h` with the QNX `sched_param` sporadic
  fields and policy numbers, `sys/neutrino.h`, `pthread.h`, `stdio.h`, `string.h`,
  `signal.h`, `errno.h`, `time.h`, `sys/types.h`, `unistd.h`).
* `model.c`: the stub bodies, the system model and call log, the harness helpers, and the
  `#include` of the real `actuate.c`.
* `p1_critical.c` … `p6_eventaction.c`: one harness per property.
* `run.sh`: runs every proof and prints a table of PASS/FAIL against the expected result.
* `results/`: the CBMC logs of the last `run.sh` run, with full counterexample traces
  available by rerunning a proof with `--trace --property <id>`.
