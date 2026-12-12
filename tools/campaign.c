/*
 * campaign - blind fault campaign. Picks a random fault and start time for each run,
 * injects it, and writes the answer key to a file orbitraced never reads. Scoring
 * (answer key vs verdicts.jsonl) happens afterwards on the ground: ground/score.py.
 *
 * Usage: campaign [runs=30] [seed]
 */
#include "fsw.h"
#include "orbitrace.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define FAULT_MS 3000

static void sleep_ms(long ms)
{
    struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

/* Harm done by one fault: attitude_ctl's jobs that finished between the fault's start and
 * one second after its end, read from the same heartbeat ring orbitraced reads. The ring
 * holds 2.56 s at 100 Hz, so it is drained every 100 ms while the window is open. */
typedef struct { unsigned jobs, misses; double worst_ms; } harm_t;
static ot_task_t *attitude(ot_shm_t *s)
{
    for (int i = 0; i < OT_MAX_TASKS; i++)
        if (s->tasks[i].active == 1 && strcmp(s->tasks[i].name, "attitude_ctl") == 0) return &s->tasks[i];
    return NULL;
}
static harm_t watch_window(ot_shm_t *s, uint64_t from, uint64_t to)
{
    harm_t h = { 0, 0, 0 };
    ot_task_t *t = attitude(s);
    uint64_t seen = t ? __atomic_load_n(&t->head, __ATOMIC_ACQUIRE) : 0;
    while (ot_now_ns() < to + 50000000ull) {
        sleep_ms(100);
        ot_task_t *now_t = attitude(s);              /* re-find: a watchdog reset re-registers it */
        if (!now_t) continue;
        if (now_t != t) { t = now_t; seen = __atomic_load_n(&t->head, __ATOMIC_ACQUIRE); continue; }
        uint64_t head = __atomic_load_n(&t->head, __ATOMIC_ACQUIRE);
        if (head - seen > OT_RING) seen = head - OT_RING;
        for (; seen < head; seen++) {
            ot_job_t *j = &t->ring[seen % OT_RING];
            if (j->finish_ns < from || j->finish_ns > to) continue;
            double resp = (double)(j->finish_ns - j->release_ns) / 1e6;
            h.jobs++;
            if (resp > t->deadline_ns / 1e6) h.misses++;
            if (resp > h.worst_ms) h.worst_ms = resp;
        }
    }
    return h;
}

int main(int argc, char **argv)
{
    int runs = argc > 1 ? atoi(argv[1]) : 30;
    unsigned seed = argc > 2 ? (unsigned)atoi(argv[2]) : (unsigned)time(NULL);
    srand(seed);
    fsw_ctl_t *c = fsw_map(0);
    if (!c) { fprintf(stderr, "flight software not running\n"); return 1; }
    ot_shm_t *shm = ot_map(0, 5000);
    if (!shm) { fprintf(stderr, "orbitraced not running\n"); return 1; }

    mkdir("/data/orbitrace", 0755);
    mkdir("/data/orbitrace/campaign", 0755);
    char path[128];
    snprintf(path, sizeof(path), "/data/orbitrace/campaign/answers-%u.csv", seed);
    FILE *f = fopen(path, "w");
    if (!f) { perror(path); return 1; }
    fprintf(f, "run,fault,start_ns,end_ns,mode,jobs,misses,worst_ms,wdt_resets\n");
    printf("campaign: %d blind runs, seed %u, answer key %s\n", runs, seed, path);

    const int faults[] = { FAULT_AI_SPIKE, FAULT_INVERSION, FAULT_SLOW_SERVER, FAULT_DRIFT,
                           FAULT_NAV_SEARCH, FAULT_SEU_HANG, FAULT_SEU_RUNAWAY };
    const int nfaults = (int)(sizeof(faults) / sizeof(faults[0]));
    for (int r = 1; r <= runs; r++) {
        sleep_ms(5000 + rand() % 4000);               /* clean gap (plus 1 s of the window above) */
        /* Safe mode switches the payload off, so a payload fault would have nothing to
         * act on: wait for the mode manager to leave safe mode (recorded in the key). */
        int waited = 0;
        while (c->mode == MODE_SAFE && waited < 30000) { sleep_ms(200); waited += 200; }
        int fault = faults[rand() % nfaults];
        /* The payload is also off in eclipse: payload faults wait for sunlight. */
        int payload = fault == FAULT_AI_SPIKE || fault == FAULT_INVERSION;
        while (payload && (c->eclipse || c->mode == MODE_SAFE) && waited < 60000) { sleep_ms(200); waited += 200; }
        uint64_t now = ot_now_ns();
        c->fault = FAULT_NONE;
        c->fault_start_ns = now;
        c->fault_until_ns = now + FAULT_MS * 1000000ull;
        __atomic_add_fetch(&c->fault_seq, 1, __ATOMIC_RELEASE);
        __atomic_store_n(&c->fault, fault, __ATOMIC_RELEASE);
        int m = c->mode, ecl = c->eclipse;
        uint32_t resets0 = c->wdt_resets;
        printf("run %d/%d injected\n", r, runs);  /* the fault name is not shown */
        fflush(stdout);
        uint64_t end = now + FAULT_MS * 1000000ull;
        /* the fault ends by itself at fault_until_ns; the harm is counted until 1 s later */
        harm_t h = watch_window(shm, now, end + 1000000000ull);
        c->fault = FAULT_NONE;
        fprintf(f, "%d,%s,%llu,%llu,%s%s,%u,%u,%.2f,%u\n", r, fsw_fault_names[fault], (unsigned long long)now,
                (unsigned long long)end, m >= 0 && m < MODE_COUNT ? fsw_mode_names[m] : "?", ecl ? "/eclipse" : "",
                h.jobs, h.misses, h.worst_ms, c->wdt_resets - resets0);
        fflush(f);
    }
    sleep_ms(3000);
    fclose(f);
    printf("campaign: done; score with ground/score.py\n");
    return 0;
}
