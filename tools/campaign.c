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
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define FAULT_MS 3000

static void sleep_ms(long ms)
{
    struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

int main(int argc, char **argv)
{
    int runs = argc > 1 ? atoi(argv[1]) : 30;
    unsigned seed = argc > 2 ? (unsigned)atoi(argv[2]) : (unsigned)time(NULL);
    srand(seed);
    fsw_ctl_t *c = fsw_map(0);
    if (!c) { fprintf(stderr, "flight software not running\n"); return 1; }

    mkdir("/data/orbitrace", 0755);
    mkdir("/data/orbitrace/campaign", 0755);
    char path[128];
    snprintf(path, sizeof(path), "/data/orbitrace/campaign/answers-%u.csv", seed);
    FILE *f = fopen(path, "w");
    if (!f) { perror(path); return 1; }
    fprintf(f, "run,fault,start_ns,end_ns,mode\n");
    printf("campaign: %d blind runs, seed %u, answer key %s\n", runs, seed, path);

    const int faults[] = { FAULT_AI_SPIKE, FAULT_INVERSION, FAULT_SLOW_SERVER, FAULT_DRIFT,
                           FAULT_NAV_SEARCH };
    const int nfaults = (int)(sizeof(faults) / sizeof(faults[0]));
    for (int r = 1; r <= runs; r++) {
        sleep_ms(6000 + rand() % 4000);               /* clean gap, random length */
        /* Safe mode switches the payload off, so a payload fault would have nothing to
         * act on: wait for the mode manager to leave safe mode (recorded in the key). */
        int waited = 0;
        while (c->mode == MODE_SAFE && waited < 30000) { sleep_ms(200); waited += 200; }
        int fault = faults[rand() % nfaults];
        uint64_t now = ot_now_ns();
        c->fault = FAULT_NONE;
        c->fault_start_ns = now;
        c->fault_until_ns = now + FAULT_MS * 1000000ull;
        __atomic_add_fetch(&c->fault_seq, 1, __ATOMIC_RELEASE);
        __atomic_store_n(&c->fault, fault, __ATOMIC_RELEASE);
        int m = c->mode;
        fprintf(f, "%d,%s,%llu,%llu,%s\n", r, fsw_fault_names[fault], (unsigned long long)now,
                (unsigned long long)(now + FAULT_MS * 1000000ull),
                m >= 0 && m < MODE_COUNT ? fsw_mode_names[m] : "?");
        fflush(f);
        printf("run %d/%d injected\n", r, runs);  /* the fault name is not shown */
        fflush(stdout);
        sleep_ms(FAULT_MS);
        c->fault = FAULT_NONE;
    }
    sleep_ms(3000);
    fclose(f);
    printf("campaign: done; score with ground/score.py\n");
    return 0;
}
