/*
 * mem_scrub - background EDAC memory scrubbing. Radiation flips bits in RAM; the scrubber
 * reads every word so the error-correcting hardware repairs single-bit errors before a
 * second hit makes them uncorrectable. Here: 1 ms of CPU every 20 ms at priority 5,
 * a 50 Hz background rate group that is monitored but never critical.
 */
#include "fsw.h"
#include "orbitrace.h"

#include <stdio.h>
#include <time.h>

#define PERIOD_NS 20000000ull

int main(void)
{
    if (fsw_task_setup("mem_scrub", 5, SCHED_RR) == -1) return 1;
    int h = ot_task_register("mem_scrub", PERIOD_NS, PERIOD_NS, 0);
    fsw_ctl_t *c = fsw_map(0);
    printf("mem_scrub: running, 1 ms every 20 ms\n");
    struct timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    for (;;) {
        next.tv_nsec += (long)PERIOD_NS;
        if (next.tv_nsec >= 1000000000L) { next.tv_sec++; next.tv_nsec -= 1000000000L; }
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
        uint64_t rel = (uint64_t)next.tv_sec * 1000000000ull + (uint64_t)next.tv_nsec;
        ot_job_begin(h, rel);
        ot_spin_cpu_ns(fsw_work(c, 1000000ull));
        ot_job_end(h);
    }
}
