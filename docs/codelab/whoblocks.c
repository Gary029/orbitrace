/* whoblocks.c - codelab steps 3 and 4: ask the QNX kernel who is waiting on whom, then fix it live.
 * Build: qcc -Vgcc_ntox86_64 -O2 -o whoblocks whoblocks.c
 * Run:   ./whoblocks <pid>        report the first 3 times a thread of <pid> is stuck on a mutex
 *        ./whoblocks <pid> fix    also boost the lock holder to the waiter's priority (SchedSet)
 * Needs root (it reads another process's /proc entry and changes its scheduling). */
#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/neutrino.h>
#include <sys/procfs.h>
#include <sys/states.h>

#define MAXT     8      /* thread ids 1..MAXT */
#define PERIOD   5      /* ms between samples */
#define WINDOW   4      /* CPU% is measured over the last WINDOW samples (20 ms) */

static const char *state_name(int s)
{
    switch (s) {
    case STATE_RUNNING:   return "RUNNING";
    case STATE_READY:     return "READY";
    case STATE_MUTEX:     return "MUTEX";
    case STATE_NANOSLEEP: return "NANOSLEEP";
    case STATE_JOIN:      return "JOIN";
    case STATE_CONDVAR:   return "CONDVAR";
    case STATE_SEM:       return "SEM";
    case STATE_SEND:      return "SEND";
    case STATE_REPLY:     return "REPLY";
    case STATE_RECEIVE:   return "RECEIVE";
    default:              return "other";
    }
}

static uint64_t ns(const struct timespec *t) { return t->tv_sec * 1000000000ull + t->tv_nsec; }

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: whoblocks <pid> [fix]\n"); return 2; }
    pid_t pid = atoi(argv[1]);
    int fix = argc > 2 && strcmp(argv[2], "fix") == 0;

    char path[64];
    snprintf(path, sizeof path, "/proc/%d/ctl", pid);
    int ctl = open(path, O_RDONLY);
    snprintf(path, sizeof path, "/proc/%d/as", pid);
    int as = open(path, O_RDONLY);                 /* to read the mutex's owner field */
    if (ctl == -1 || as == -1) { perror("open /proc"); return 1; }

    /* Sample from above the threads we watch, on whatever CPU is free. */
    setvbuf(stdout, NULL, _IOLBF, 0);
    struct sched_param me = { .sched_priority = 60 };
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &me);

    clockid_t cid[MAXT + 1];
    uint64_t cpu[MAXT + 1][WINDOW + 1];
    for (int t = 1; t <= MAXT; t++) {
        cid[t] = ClockId(pid, t);
        for (int k = 0; k <= WINDOW; k++) cpu[t][k] = 0;
    }

    int reports = 0, stuck = 0, boosted_tid = 0, boosted_from = 0, boosts = 0;
    for (int n = 0; reports < 3 || fix; n++) {
        procfs_status st[MAXT + 1];
        int alive[MAXT + 1], waiter = 0;
        for (int t = 1; t <= MAXT; t++) {
            memset(&st[t], 0, sizeof st[t]);
            st[t].tid = t;
            alive[t] = devctl(ctl, DCMD_PROC_TIDSTATUS, &st[t], sizeof st[t], NULL) == EOK
                       && st[t].tid == (unsigned)t;
            struct timespec ts;
            memmove(&cpu[t][1], &cpu[t][0], WINDOW * sizeof cpu[t][0]);
            cpu[t][0] = alive[t] && cid[t] != -1 && clock_gettime(cid[t], &ts) == 0 ? ns(&ts) : 0;
            if (alive[t] && st[t].state == STATE_MUTEX && !waiter) waiter = t;
        }
        if (!alive[1] && n > 0) break;             /* the process exited */

        /* A mutex is a struct _sync in the process's memory; blocked.sync.sync is its address.
         * The low 16 bits of its __owner field are the owning thread's id. */
        int holder = 0;
        if (waiter) {
            struct _sync m;
            if (pread(as, &m, sizeof m, (off_t)st[waiter].blocked.sync.sync) == sizeof m)
                holder = m.__owner & 0xffff;
            if (holder > MAXT) holder = 0;
        }

        stuck = waiter ? stuck + 1 : 0;
        if (stuck == WINDOW && reports < 3) {      /* blocked for a whole window: show why */
            printf("\nthread %d has waited on mutex %#lx for %d ms; held by thread %d\n",
                   waiter, (unsigned long)st[waiter].blocked.sync.sync, WINDOW * PERIOD, holder);
            printf("  tid  state       prio/real  CPU in last %d ms\n", WINDOW * PERIOD);
            for (int t = 1; t <= MAXT; t++) {
                if (!alive[t]) continue;
                double pct = (cpu[t][0] - cpu[t][WINDOW]) / (WINDOW * PERIOD * 1e4);
                printf("  %3d  %-10s  %3d / %-3d  %5.0f%%%s%s\n", t, state_name(st[t].state),
                       st[t].priority, st[t].real_priority, pct,
                       t == waiter ? "   <- waiting" : "", t == holder ? "   <- holds the lock" : "");
            }
            reports++;
        }

        /* Step 4, live: priority inheritance from the outside. */
        if (fix && waiter && holder && !boosted_tid && st[holder].priority < st[waiter].priority) {
            struct sched_param p = { .sched_priority = st[waiter].priority };
            if (SchedSet(pid, holder, SCHED_NOCHANGE, &p) != -1) { boosted_tid = holder; boosted_from = st[holder].priority; boosts++; }
        } else if (boosted_tid && !waiter) {
            struct sched_param p = { .sched_priority = boosted_from };   /* undo the boost */
            SchedSet(pid, boosted_tid, SCHED_NOCHANGE, &p);
            boosted_tid = 0;
        }

        struct timespec d = { 0, PERIOD * 1000000L };
        nanosleep(&d, NULL);
    }
    if (fix) printf("boosted the lock holder %d times\n", boosts);
    return 0;
}
