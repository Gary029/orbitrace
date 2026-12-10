/*
 * actuate.c - F4 Contain. The smallest action that protects the late task, applied to
 * the culprit only, logged and undone automatically:
 *   cpu_hog            -> SCHED_SPORADIC budget 1 ms per 10 ms (drops to prio 5 after)
 *   priority_inversion -> boost the lock holder to the waiting task's priority until it
 *                         releases the lock (manual priority inheritance)
 *   slow_server        -> kill it; fsw_launch restarts it
 *   lock_holder, self_drift, unknown -> advise only
 * Never acts on a task registered as critical; at most one action per thread at a time.
 */
#include "orbitraced.h"

#include <errno.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/neutrino.h>
#include <time.h>
#include <unistd.h>

#define MAX_ACTIONS 16

typedef struct {
    int      used, kind;
    int      pid, tid, lock;
    int      orig_policy;
    struct sched_param orig;
    uint64_t until_ns;
    char     who[OT_NAME_LEN];
} action_t;

static action_t acts[MAX_ACTIONS];
static pthread_mutex_t act_lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t last_restart_ns;

static int is_critical(int pid)
{
    for (int i = 0; i < OT_MAX_TASKS; i++)
        if (g.shm->tasks[i].active == 1 && g.shm->tasks[i].pid == pid && g.shm->tasks[i].critical) return 1;
    return 0;
}

static action_t *slot_for(int pid, int tid)
{
    for (int i = 0; i < MAX_ACTIONS; i++)
        if (acts[i].used && acts[i].pid == pid && acts[i].tid == tid) return NULL; /* already acting */
    for (int i = 0; i < MAX_ACTIONS; i++) if (!acts[i].used) return &acts[i];
    return NULL;
}

static int save_sched(action_t *a)
{
    thr_t t;
    if (thr_status(a->pid, a->tid, &t, NULL) == -1) return -1;
    memset(&a->orig, 0, sizeof(a->orig));
    a->orig.sched_priority = t.real_prio;
    a->orig_policy = t.policy;
    return 0;
}

static void restore(action_t *a)
{
    if (SchedSet(a->pid, a->tid, a->orig_policy, &a->orig) == -1 && errno != ESRCH)
        printf("orbitraced: undo on %s failed: %s\n", a->who, strerror(errno));
    else
        printf("orbitraced: undo: %s back to prio %d\n", a->who, a->orig.sched_priority);
    fflush(stdout);
    a->used = 0;
}

void actuate(verdict_t *v)
{
    if (g.advise_only) { snprintf(v->action, sizeof(v->action), "advise only (mode)"); return; }
    if (v->culprit_pid <= 0 || is_critical(v->culprit_pid)) {
        snprintf(v->action, sizeof(v->action), v->culprit_pid > 0 ? "advise only (culprit is critical)"
                                                                  : "advise only");
        return;
    }
    pthread_mutex_lock(&act_lock);
    action_t *a = NULL;
    uint64_t now = ot_now_ns();

    switch (v->cause) {
    case CAUSE_CPU_HOG:
        if (!(a = slot_for(v->culprit_pid, v->culprit_tid))) {
            snprintf(v->action, sizeof(v->action), "already contained");
            break;
        }
        memset(a, 0, sizeof(*a));
        a->pid = v->culprit_pid; a->tid = v->culprit_tid; a->kind = v->cause;
        snprintf(a->who, sizeof(a->who), "%s", v->culprit);
        if (save_sched(a) == 0) {
            struct sched_param p;
            memset(&p, 0, sizeof(p));
            p.sched_priority = a->orig.sched_priority;
            p.sched_ss_low_priority = 5;
            p.sched_ss_max_repl = 4;
            p.sched_ss_init_budget.tv_nsec = 1000000;   /* C = 1 ms */
            p.sched_ss_repl_period.tv_nsec = 10000000;  /* T = 10 ms */
            if (SchedSet(a->pid, a->tid, SCHED_SPORADIC, &p) == 0) {
                a->used = 1; a->until_ns = now + 8000000000ull;
                snprintf(v->action, sizeof(v->action),
                         "capped %s to a 1 ms / 10 ms sporadic budget for 8 s", v->culprit);
            } else {
                snprintf(v->action, sizeof(v->action), "SchedSet failed: %s", strerror(errno));
            }
        }
        break;

    case CAUSE_PRIORITY_INVERSION: {
        thr_t late;
        int boost = 50;
        if (thr_status(g.tasks[v->task].pid, g.tasks[v->task].tid, &late, NULL) == 0) boost = late.real_prio;
        if (!(a = slot_for(v->culprit_pid, v->culprit_tid))) {
            snprintf(v->action, sizeof(v->action), "already contained");
            break;
        }
        memset(a, 0, sizeof(*a));
        a->pid = v->culprit_pid; a->tid = v->culprit_tid; a->kind = v->cause; a->lock = -1;
        for (int i = 0; i < OT_MAX_LOCKS; i++)
            if (g.shm->locks[i].active == 1 && strcmp(g.shm->locks[i].name, v->lock) == 0) a->lock = i;
        snprintf(a->who, sizeof(a->who), "%s", v->culprit);
        if (save_sched(a) == 0) {
            struct sched_param p;
            memset(&p, 0, sizeof(p));
            p.sched_priority = boost;
            if (SchedSet(a->pid, a->tid, SCHED_FIFO, &p) == 0) {
                a->used = 1; a->until_ns = now + 5000000000ull;
                snprintf(v->action, sizeof(v->action),
                         "boosted lock holder %s from prio %d to %d until it releases %s",
                         v->culprit, a->orig.sched_priority, boost, v->lock);
            } else {
                snprintf(v->action, sizeof(v->action), "SchedSet failed: %s", strerror(errno));
            }
        }
        break;
    }

    case CAUSE_SLOW_SERVER:
        if (now - last_restart_ns < 5000000000ull) {
            snprintf(v->action, sizeof(v->action), "restart suppressed (one per 5 s)");
        } else if (kill(v->culprit_pid, SIGKILL) == 0) {
            last_restart_ns = now;
            snprintf(v->action, sizeof(v->action), "restarted %s (pid %d) via the supervisor",
                     v->culprit, v->culprit_pid);
        } else {
            snprintf(v->action, sizeof(v->action), "restart failed: %s", strerror(errno));
        }
        break;

    case CAUSE_SELF_DRIFT:
        snprintf(v->action, sizeof(v->action), "advise only: the late task itself got slower");
        break;
    default:
        snprintf(v->action, sizeof(v->action), "advise only");
        break;
    }
    pthread_mutex_unlock(&act_lock);
    printf("orbitraced: incident %d: %s -> %s; %s\n", v->incident, v->late_task, v->culprit, v->action);
    fflush(stdout);
}

int undo_all(void)
{
    int n = 0;
    pthread_mutex_lock(&act_lock);
    for (int i = 0; i < MAX_ACTIONS; i++) if (acts[i].used) { restore(&acts[i]); n++; }
    pthread_mutex_unlock(&act_lock);
    return n;
}

void *undo_main(void *arg)
{
    (void)arg;
    ot_set_prio(SCHED_FIFO, 58);
    for (;;) {
        struct timespec ts = { 0, 50000000L };
        nanosleep(&ts, NULL);
        uint64_t now = ot_now_ns();
        pthread_mutex_lock(&act_lock);
        for (int i = 0; i < MAX_ACTIONS; i++) {
            action_t *a = &acts[i];
            if (!a->used) continue;
            int released = a->kind == CAUSE_PRIORITY_INVERSION && a->lock >= 0 &&
                           !(g.shm->locks[a->lock].holder_pid == a->pid &&
                             g.shm->locks[a->lock].holder_tid == a->tid);
            if (released || now >= a->until_ns) restore(a);
        }
        pthread_mutex_unlock(&act_lock);
    }
    return NULL;
}
