/*
 * nav_filter - the 10 Hz navigation rate group: propagate the orbit and attitude estimate
 * from the gyro, then correct it with a star-tracker fix (an extended Kalman filter step).
 *
 * Its priority (55) is above the 100 Hz attitude loop (50). Rate-monotonic scheduling
 * says the shorter period should have the higher priority; with a 2 ms job every 100 ms
 * the mistake is invisible. When the star tracker loses lock, the filter falls back to
 * a full-sky "lost in space" search (25 ms per job, FAULT_NAV_SEARCH) and the attitude
 * loop starts missing deadlines. Orbitrace names nav_filter and the ordering mistake.
 *
 * Radiation upsets (FAULT_SEU_HANG, FAULT_SEU_RUNAWAY) corrupt the process's own state, so
 * they last until the process restarts (or, standing in for a ground operator's eventual
 * reset, until the fault window ends):
 *   hang     a flipped bit in the expected star-tracker frame number: the job waits for a
 *            frame that never arrives (blocked on a semaphore nobody posts, no CPU used);
 *   runaway  a flipped bit in a loop bound: the job never finishes (100% CPU at prio 55,
 *            which starves the 100 Hz loop until the hardware watchdog resets the computer).
 * A freshly started process ignores an upset injected before it started.
 *
 * It sleeps on clock_nanosleep, not a timer pulse. A pulse carries its own priority and
 * the receiving thread runs at it (message-driven priority), so re-prioritising a
 * pulse-driven thread with SchedSet lasts only until its next pulse: found the hard way
 * when Orbitrace's reorder of this task was undone at every 10 Hz tick.
 */
#include "fsw.h"
#include "orbitrace.h"

#include <errno.h>
#include <semaphore.h>
#include <stdio.h>
#include <sys/neutrino.h>
#include <time.h>

#define PERIOD_NS   100000000ull
#define DEADLINE_NS 100000000ull

/* gyro-only propagation in safe mode; full filter otherwise */
static const uint64_t work_by_mode[MODE_COUNT] = { 1000000ull, 2000000ull, 2000000ull, 2000000ull };
#define SEARCH_NS   25000000ull

int main(void)
{
    if (fsw_task_setup("nav_filter", 55, SCHED_FIFO) == -1) return 1;
    fsw_ctl_t *c = fsw_map(0);
    if (!c) { perror("fsw_map"); return 1; }
    int h = ot_task_register("nav_filter", PERIOD_NS, DEADLINE_NS, 1);
    printf("nav_filter: running, period 100 ms, prio 55\n");

    uint64_t t0 = ot_now_ns() + PERIOD_NS, k = 0;
    uint32_t seen_seq = __atomic_load_n(&c->fault_seq, __ATOMIC_ACQUIRE);  /* upsets before we started */
    sem_t frame;                    /* posted by the star tracker driver; here: never */
    sem_init(&frame, 0, 0);
    for (;;) {
        uint64_t release = t0 + k * PERIOD_NS;
        struct timespec at = { (time_t)(release / 1000000000ull), (long)(release % 1000000000ull) };
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &at, NULL);
        k++;
        ot_job_begin(h, release);
        int mode = c->mode;
        uint64_t work = work_by_mode[mode >= 0 && mode < MODE_COUNT ? mode : MODE_NOMINAL];
        if (fsw_fault_active(c, FAULT_NAV_SEARCH)) work = SEARCH_NS;   /* lost in space */
        uint32_t seq = __atomic_load_n(&c->fault_seq, __ATOMIC_ACQUIRE);
        if (seq != seen_seq && fsw_fault_active(c, FAULT_SEU_HANG)) {
            seen_seq = seq;
            uint64_t until = c->fault_until_ns;
            struct timespec at = { (time_t)(until / 1000000000ull), (long)(until % 1000000000ull) };
            while (sem_timedwait_monotonic(&frame, &at) == -1 && errno == EINTR) {}
        } else if (seq != seen_seq && fsw_fault_active(c, FAULT_SEU_RUNAWAY)) {
            seen_seq = seq;
            while (ot_now_ns() < c->fault_until_ns) ot_spin_cpu_ns(1000000ull);
        }
        ot_spin_cpu_ns(fsw_work(c, work));
        ot_job_end(h);
        uint64_t end = ot_now_ns();
        if (t0 + k * PERIOD_NS <= end) k = (end - t0) / PERIOD_NS + 1;
    }
}
