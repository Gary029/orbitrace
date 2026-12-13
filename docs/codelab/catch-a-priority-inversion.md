# Catch a priority inversion on QNX 8.0 in 30 minutes

In 1997 NASA's Mars Pathfinder kept resetting on Mars. A low-priority task held a shared
lock, a medium-priority task kept it off the CPU, and the high-priority bus task missed its
deadline, so a watchdog reset the computer. The lock had been created without priority
inheritance.

In this codelab you recreate that bug on QNX 8.0, **see it with the kernel's own data**
(no debugger, no trace viewer), and fix it. You will use three QNX features that make this
possible from a normal user-space program:

- `devctl(DCMD_PROC_TIDSTATUS)`: any thread's state, priority and what it is blocked on
- `ClockId(pid, tid)`: any thread's CPU-time clock
- `SchedSet()`: change another thread's scheduling, live

**You need:** QNX SDP 8.0 (free via QNX Everywhere) and a QEMU target built with
`mkqnximage`. This repository's [setup guide](../SETUP.md) does both on Windows (WSL2) or
Ubuntu in about an hour. **Time:** 30 minutes once the target boots.

---

## 1. Three threads and one lock (5 min)

Create `inversion.c`. A high-priority thread needs a lock every 10 ms; a low-priority thread
holds it for a while; a medium-priority thread just computes. All three share one CPU.

```c
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/neutrino.h>

static pthread_mutex_t lock;
static volatile int stop;

static uint64_t now_ns(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000000000ull + ts.tv_nsec;
}
static void spin_cpu_ms(int ms) {                 /* burn CPU time, not wall time */
    struct timespec t0, t; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t0);
    do clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    while ((t.tv_sec - t0.tv_sec) * 1000 + (t.tv_nsec - t0.tv_nsec) / 1000000 < ms);
}
static void pin_and_prio(int prio) {
    ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(uintptr_t)0x1);   /* everyone on CPU 0 */
    struct sched_param sp = { .sched_priority = prio };
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
}

static void *high(void *a) {                      /* the "bus" task: 1 ms of work in a 10 ms period */
    (void)a; pin_and_prio(50);
    while (!stop) {
        uint64_t t0 = now_ns();
        pthread_mutex_lock(&lock); spin_cpu_ms(1); pthread_mutex_unlock(&lock);
        double ms = (now_ns() - t0) / 1e6;
        if (ms > 10) printf("high: DEADLINE MISS, job took %.1f ms\n", ms);
        usleep(10000);
    }
    return NULL;
}
static void *low(void *a) {                       /* the "weather" task: a 6 ms critical section */
    (void)a; pin_and_prio(10);
    while (!stop) { pthread_mutex_lock(&lock); spin_cpu_ms(6); pthread_mutex_unlock(&lock); usleep(100000); }
    return NULL;
}
static void *medium(void *a) {                    /* the "communications" task: 20 ms bursts, 4 ms gaps */
    (void)a; pin_and_prio(30);
    while (!stop) { spin_cpu_ms(20); usleep(4000); }
    return NULL;
}

int main(int argc, char **argv) {
    pthread_mutexattr_t at; pthread_mutexattr_init(&at);
    int inherit = argc > 1 && strcmp(argv[1], "fixed") == 0;
    pthread_mutexattr_setprotocol(&at, inherit ? PTHREAD_PRIO_INHERIT : PTHREAD_PRIO_NONE);
    pthread_mutex_init(&lock, &at);
    printf("mutex protocol: %s\n", inherit ? "PTHREAD_PRIO_INHERIT" : "PTHREAD_PRIO_NONE (Pathfinder)");
    pthread_t h, l, m;
    pthread_create(&l, NULL, low, NULL); usleep(5000);
    pthread_create(&h, NULL, high, NULL);
    pthread_create(&m, NULL, medium, NULL);
    sleep(10); stop = 1;
    pthread_join(h, NULL); pthread_join(l, NULL); pthread_join(m, NULL);
    return 0;
}
```

The complete, tested program (with a job and miss counter) is
[`inversion.c`](inversion.c) next to this page. Build and copy it to the target:

```bash
source scripts/env.sh
qcc -Vgcc_ntox86_64 -O2 -o inversion inversion.c
scp inversion root@$(bash scripts/image.sh ip):/tmp/
```

## 2. Watch the deadline misses (3 min)

```bash
ssh root@<target-ip> /tmp/inversion
```

You should see `high: DEADLINE MISS` lines. On our QEMU target (QNX 8.0, KVM) a 10-second
run gave:

```
high: DEADLINE MISS, job took 25.4 ms
683 jobs, 75 deadline misses
```

Why 25 ms: the low thread only gets the CPU in the medium thread's 4 ms gaps, so it is always
caught holding the lock when the medium thread's 20 ms burst starts. Note: QNX mutexes inherit
priority **by default**; we asked for `PTHREAD_PRIO_NONE` explicitly, which is the
configuration Pathfinder flew with.

## 3. Ask the kernel who is waiting on whom (10 min)

While `inversion` runs, a second program can see exactly why `high` is late. Every thread's
state is one `devctl()` away:

```c
procfs_status st;
int fd = open("/proc/<pid>/ctl", O_RDONLY);
memset(&st, 0, sizeof st);
st.tid = tid;                                   /* which thread */
devctl(fd, DCMD_PROC_TIDSTATUS, &st, sizeof st, NULL);
/* st.state             STATE_MUTEX, STATE_READY, STATE_RUNNING, ...
 * st.priority          current (possibly boosted) priority
 * st.real_priority     the thread's own priority
 * st.blocked.sync.sync address of the mutex it is waiting on */
```

How much CPU each thread used in a window:

```c
clockid_t id = ClockId(pid, tid);
struct timespec ts; clock_gettime(id, &ts);    /* read twice, subtract */
```

And who holds the lock: a QNX mutex is a `struct _sync` in the process's memory. Read it
through `/proc/<pid>/as` at the address the kernel just gave you; the low 16 bits of its
`__owner` field are the owner's thread id.

```c
struct _sync m;
pread(as_fd, &m, sizeof m, (off_t)st.blocked.sync.sync);
int holder = m.__owner & 0xffff;
```

[`whoblocks.c`](whoblocks.c) puts these together: it samples every thread of a process every
5 ms and, when one has been stuck on a mutex for 20 ms, prints all of them. Build it, start
`inversion`, and point `whoblocks` at it:

```bash
qcc -Vgcc_ntox86_64 -O2 -o whoblocks docs/codelab/whoblocks.c
scp whoblocks root@<target-ip>:/tmp/
ssh root@<target-ip>
# on the target:
/tmp/inversion > /tmp/inv.out &
/tmp/whoblocks $(pidin -f an | grep inversion | awk '{print $1}')
```

On our target:

```
thread 3 has waited on mutex 0x3532ba3020 for 20 ms; held by thread 2
  tid  state       prio/real  CPU in last 20 ms
    1  NANOSLEEP    10 / 10       0%
    2  READY        10 / 10      23%   <- holds the lock
    3  MUTEX        50 / 50       0%   <- waiting
    4  RUNNING      30 / 30      96%
```

(Thread 1 is `main`, 2 is `low`, 3 is `high`, 4 is `medium`.) That table **is** the
diagnosis: the high thread waits on a lock, the holder is ready but not running, and a
medium thread has the CPU. No debugger, no trace viewer, no change to the program being
watched.

## 4. Fix it live, then fix it properly (7 min)

**Live (what Orbitrace does on board):** boost the lock holder to the waiter's priority until
the waiter gets the lock, then put it back. That is priority inheritance, applied from outside:

```c
struct sched_param p = { .sched_priority = 50 };
SchedSet(pid, holder_tid, SCHED_NOCHANGE, &p);  /* needs root (PROCMGR_AID_SCHEDULE) */
```

`whoblocks <pid> fix` does this every time it sees the inversion:

```bash
/tmp/inversion > /tmp/inv.out &
/tmp/whoblocks $(pidin -f an | grep inversion | awk '{print $1}') fix
tail -1 /tmp/inv.out
```

On our target: `boosted the lock holder 72 times`, then `784 jobs, 14 deadline misses`,
down from 75. Why not zero: `whoblocks` looks every 5 ms, so `high` has often already waited
5 ms before the boost, and the holder still needs up to 6 ms of CPU. A monitor outside the
program can shrink the damage, not remove it.

**Properly:** rebuild the lock with inheritance and run again:

```bash
/tmp/inversion fixed
```

On our target: `811 jobs, 0 deadline misses`. The kernel boosts the holder the instant `high`
blocks, so `high` waits at most for the rest of the 6 ms critical section.

## 5. Let Orbitrace do it for you (5 min)

Orbitrace automates steps 3 and 4 for every periodic task on the system, and also covers what
priority inheritance cannot: semaphores, slow message-passing servers and CPU hogs. Start it
with the demo flight software and give it about 40 seconds to learn each task's normal
timing:

```bash
ssh root@<target-ip> sh /data/orbitrace/bin/target-run.sh start
sleep 40
ssh root@<target-ip> /data/orbitrace/bin/fsw_inject inversion
```

The inversion fault needs the payload thread `ai_detector`, which the demo satellite
switches off for 30 s of every 90 s orbit while it is in eclipse. If no new verdict
appears, wait 30 seconds and inject again (`tail /data/orbitrace/fsw.log` shows
`eclipse exit`). Verdicts are appended to `/data/orbitrace/verdicts.jsonl` as JSON; this
prints the blame chain of the latest inversion:

```bash
ssh root@<target-ip> 'grep priority_inversion /data/orbitrace/verdicts.jsonl | tail -1 |
  sed -e "s/.*\"chain\":\[\"//" -e "s/\"\],\"action\":\"/\naction: /" \
      -e "s/\",\"blackbox.*//" -e "s/\",\"/\n/g"'
```

On our target:

```
attitude_ctl is blocked in MsgSend to bus_server
bus_server waits on lock telemetry_lock held by hk_logger
holder hk_logger (prio 10) is READY but starved of CPU
pre-empted by ai_detector (prio 30), 83% of the window
action: boosted lock holder hk_logger from prio 10 to 50 until it releases telemetry_lock
```

This is the same chain as your `whoblocks` table, one level deeper: the late task is not
waiting on the lock itself but on a server (`bus_server`) that is. The ground station
(`python3 ground/server.py`, then http://localhost:8080) shows the same verdict, the
response-time chart and the action taken.

## What you learned

- QNX exposes **who is blocked on whom** through procfs, for any thread, from user space.
- **Per-thread CPU-time clocks** tell you who actually used the CPU while you were waiting.
- **`SchedSet()`** lets a supervisor fix scheduling live, and `PTHREAD_PRIO_INHERIT` (the
  QNX default) prevents this class of bug, but only for mutexes. Semaphores, slow
  message-passing servers and CPU hogs need a monitor like Orbitrace.
