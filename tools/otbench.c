/*
 * otbench - measures what liborbitrace costs a task, on the target.
 *   1. ot_job_begin() + ot_job_end() per job
 *   2. ot_mutex_lock/unlock vs plain pthread_mutex_lock/unlock (uncontended)
 * Needs orbitraced running (it owns the shared memory). Usage: otbench [iterations]
 */
#include "orbitrace.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    long n = argc > 1 ? atol(argv[1]) : 1000000;
    if (ot_attach() == -1) { fprintf(stderr, "otbench: start orbitraced first\n"); return 1; }
    int h = ot_task_register("otbench", 1000000, 1000000, 0);
    int lk = ot_lock_register("otbench_lock");

    uint64_t t0 = ot_now_ns();
    for (long i = 0; i < n; i++) { ot_job_begin(h, ot_now_ns()); ot_job_end(h); }
    double job_ns = (double)(ot_now_ns() - t0) / n;

    pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
    t0 = ot_now_ns();
    for (long i = 0; i < n; i++) { pthread_mutex_lock(&m); pthread_mutex_unlock(&m); }
    double plain_ns = (double)(ot_now_ns() - t0) / n;
    t0 = ot_now_ns();
    for (long i = 0; i < n; i++) { ot_mutex_lock(lk, &m); ot_mutex_unlock(lk, &m); }
    double wrapped_ns = (double)(ot_now_ns() - t0) / n;

    printf("otbench: %ld iterations\n", n);
    printf("heartbeat ot_job_begin+ot_job_end: %.0f ns per job (includes one ot_now_ns for the release)\n", job_ns);
    printf("mutex lock+unlock: plain %.0f ns, with lock registry %.0f ns (+%.0f ns)\n",
           plain_ns, wrapped_ns, wrapped_ns - plain_ns);

    /* Unregister so the monitor stops tracking this test task. */
    ot_shm_t *s = ot_map(0, 0);
    if (s) { s->tasks[h].active = 0; s->locks[lk].active = 0; }
    return 0;
}
