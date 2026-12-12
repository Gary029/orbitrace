/*
 * ai_detector - on-board anomaly model over the telemetry.
 *   worker  (prio 30 RR): inference, 7 ms of CPU then 3 ms idle (70% duty)
 *   preproc (prio 52 FIFO): sensor pre-processing, 0.3 ms every 20 ms
 * Faults: ai-spike makes preproc burst 14 ms; inversion makes the worker run flat out.
 * Modes: off in safe mode; preproc does 0.8 ms per frame while imaging.
 */
#include "fsw.h"
#include "orbitrace.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static fsw_ctl_t *c;
static int lock;

static void sleep_ns(long ns)
{
    struct timespec ts = { ns / 1000000000L, ns % 1000000000L };
    nanosleep(&ts, NULL);
}

static void *preproc(void *arg)
{
    (void)arg;
    ot_set_prio(SCHED_FIFO, 52);
    ot_thread_name("ai_preproc");
    for (;;) {
        /* Safe mode switches the payload off. Imaging pre-processes frames (0.8 ms). */
        if (c->mode != MODE_SAFE && !c->eclipse)          /* payload off in safe mode and eclipse */
            ot_spin_cpu_ns(fsw_fault_active(c, FAULT_AI_SPIKE) ? 14000000ull
                           : c->mode == MODE_IMAGING ? 800000ull : 300000ull);
        sleep_ns(20000000L);
    }
    return NULL;
}

int main(void)
{
    if (fsw_task_setup("ai_detector", 30, SCHED_RR) == -1) return 1;
    c = fsw_map(0);
    if (!c) { perror("fsw_map"); return 1; }
    lock = ot_lock_register(FSW_LOCK_NAME);

    pthread_t th;
    pthread_create(&th, NULL, preproc, NULL);
    printf("ai_detector: running\n");

    double mean[FSW_NVALS] = { 0 }, var[FSW_NVALS] = { 0 };
    double v[FSW_NVALS] = { 0 };
    for (;;) {
        if (c->mode == MODE_SAFE || c->eclipse) { sleep_ns(50000000L); continue; }   /* payload off */
        /* Snapshot telemetry if the store is free (else reuse the last snapshot),
         * then score it with an exponentially weighted z-score. */
        if (pthread_mutex_trylock(&c->store_lock) == 0) {
            ot_lock_acquired(lock);
            memcpy(v, c->telem, sizeof(v));
            ot_mutex_unlock(lock, &c->store_lock);
        }

        double score = 0;
        for (int i = 0; i < FSW_NVALS; i++) {
            double d = v[i] - mean[i];
            mean[i] += 0.01 * d;
            var[i] = 0.99 * var[i] + 0.01 * d * d;
            double z = var[i] > 1e-9 ? fabs(d) / sqrt(var[i]) : 0;
            if (z > score) score = z;
        }
        c->anomaly_score = (float)score;

        ot_spin_cpu_ns(7000000ull);                       /* the model's inference */
        /* Under the inversion fault, run flat out while the logger holds the lock. */
        if (!(fsw_fault_active(c, FAULT_INVERSION) && c->logger_holding))
            sleep_ns(3000000L);
    }
}
