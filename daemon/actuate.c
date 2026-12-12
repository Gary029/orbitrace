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
static uint64_t last_restart_ns, last_self_restart_ns;

/* When orbitraced last restarted any process (blame.c: a client still reconnecting to a
 * restarted server waits mid-job, using no CPU, and is not hung). */
uint64_t actuate_last_restart_ns(void)
{
    return last_restart_ns > last_self_restart_ns ? last_restart_ns : last_self_restart_ns;
}

/* ---------- escalation ladder ----------
 * Rung 1-3 are the actions above (cap, boost, restart; or reorder). Each action is
 * followed up: if the protected task still misses FOLLOW_MISSES deadlines within
 * FOLLOW_NS after it, containment failed and orbitraced asks the mission's mode manager
 * for safe mode (rung 4). The watchdog check in the sampler can jump straight to rung 4. */
#define FOLLOW_NS      1000000000ull
#define FOLLOW_MISSES  5
#define ESCALATE_GAP   20000000000ull   /* one safe-mode request per 20 s at most */
typedef struct { int used, task, incident; uint64_t misses0, t0; char what[OTD_TXT]; } follow_t;
static follow_t follows[8];
static uint64_t last_escalation_ns;
static int escalated_before;   /* separate flag: a time of 0 is a valid time (CBMC, verify/P5) */

void escalate(int incident, const char *why)
{
    /* Called from the sampler (watchdog) and the undo thread (follow-ups): the gap check and
     * its update must be one step, or both threads could request safe mode. */
    static pthread_mutex_t esc_lock = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&esc_lock);
    uint64_t now = ot_now_ns();
    if (escalated_before && now - last_escalation_ns < ESCALATE_GAP) {
        pthread_mutex_unlock(&esc_lock);
        return;
    }
    escalated_before = 1;
    last_escalation_ns = now;
    pthread_mutex_unlock(&esc_lock);
    g.escalations++;
    ot_mode_t *m = &g.shm->mode;
    int can = !g.advise_only && m->names[m->safe_mode][0];
    if (can && m->mode != m->safe_mode) {
        snprintf(m->request_why, sizeof(m->request_why), "%s", why);
        __atomic_add_fetch(&m->request_seq, 1, __ATOMIC_RELEASE);
    }
    report_escalation(incident, why, can);
}

static void follow_up(verdict_t *v)
{
    for (int i = 0; i < 8; i++) {
        if (follows[i].used) continue;
        follows[i].used = 1;
        follows[i].task = v->task;
        follows[i].incident = v->incident;
        follows[i].t0 = ot_now_ns();
        pthread_mutex_lock(&g.lock);
        follows[i].misses0 = g.tasks[v->task].misses;
        pthread_mutex_unlock(&g.lock);
        snprintf(follows[i].what, sizeof(follows[i].what), "%s", v->action);
        return;
    }
}

static void check_follow_ups(uint64_t now)
{
    for (int i = 0; i < 8; i++) {
        follow_t *f = &follows[i];
        if (!f->used || now - f->t0 < FOLLOW_NS) continue;
        f->used = 0;
        pthread_mutex_lock(&g.lock);
        uint64_t more = g.tasks[f->task].misses - f->misses0;
        char name[OT_NAME_LEN];
        snprintf(name, sizeof(name), "%s", g.tasks[f->task].name);
        pthread_mutex_unlock(&g.lock);
        if (more < FOLLOW_MISSES) continue;            /* contained */
        /* If the whole machine stalled during the follow-up window, the misses are the
         * platform's, not a sign the action failed: safe mode would not help. */
        uint64_t stalled = 0;
        pthread_mutex_lock(&g.lock);
        int ns = g.nstall < OTD_STALLS ? g.nstall : OTD_STALLS;
        for (int k = 0; k < ns; k++)
            if (g.stall_end_ns[k] >= f->t0 && g.stall_end_ns[k] <= now) stalled += g.stall_len_ns[k];
        pthread_mutex_unlock(&g.lock);
        if (stalled > 20000000ull) {
            printf("orbitraced: follow-up of incident %d inconclusive: %llu misses, but the platform stalled %.0f ms\n",
                   f->incident, (unsigned long long)more, stalled / 1e6);
            fflush(stdout);
            continue;
        }
        char why[200];
        snprintf(why, sizeof(why), "incident %d: %s missed %llu more deadlines in 1 s after \"%.80s\"",
                 f->incident, name, (unsigned long long)more, f->what);
        escalate(f->incident, why);
    }
}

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
    /* A sporadic thread's budget has to come back on undo too (found by CBMC, verify/P4):
     * read the full parameters, and do not touch a thread whose budget cannot be read. */
    if (t.policy == SCHED_SPORADIC && SchedGet(a->pid, a->tid, &a->orig) == -1) return -1;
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
    /* PUS ST[19]: the ground can disable the response to one kind of event by telecommand. */
    if (v->cause > 0 && v->cause < CAUSE_COUNT && !g_ea_enabled[v->cause]) {
        snprintf(v->action, sizeof(v->action), "advise only (event-action disabled by ground)");
        return;
    }
    /* A rate-monotonic reorder only moves the culprit below the task it starves; it keeps
     * all of its CPU, so it is allowed even when the culprit is itself critical. */
    int reorder = v->cause == CAUSE_CPU_HOG && v->rm_fix;
    /* A task stuck mid-job (hung or runaway) is already not doing its job: restarting that
     * same task is allowed even when it is critical. Only when the culprit IS the late task. */
    int self_restart = (v->cause == CAUSE_HUNG || v->cause == CAUSE_RUNAWAY) &&
                       v->task >= 0 && v->task < OT_MAX_TASKS && g.tasks[v->task].pid == v->culprit_pid;
    if (v->culprit_pid <= 0 || (!reorder && !self_restart && is_critical(v->culprit_pid))) {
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
        int saved = save_sched(a) == 0;
        /* blame computed rm_prio from a snapshot; if the culprit's priority has dropped
         * since (an inherited boost ended), "reordering" would raise it (found by CBMC,
         * verify/P1). Only ever move it down. */
        if (saved && reorder && v->rm_prio >= a->orig.sched_priority) {
            snprintf(v->action, sizeof(v->action),
                     "advise only (%s already at prio %d, at or below %d)",
                     v->culprit, a->orig.sched_priority, v->rm_prio);
        } else if (saved && reorder) {
            struct sched_param p;
            memset(&p, 0, sizeof(p));
            p.sched_priority = v->rm_prio;
            if (SchedSet(a->pid, a->tid, a->orig_policy, &p) == 0) {
                a->used = 1; a->until_ns = now + 30000000000ull;
                snprintf(v->action, sizeof(v->action),
                         "reordered %s from prio %d to %d, below the shorter-period %s, for 30 s",
                         v->culprit, a->orig.sched_priority, v->rm_prio, v->late_task);
            } else {
                snprintf(v->action, sizeof(v->action), "SchedSet failed: %s", strerror(errno));
            }
        } else if (saved) {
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

    case CAUSE_HUNG:
    case CAUSE_RUNAWAY:
        if (!self_restart) {
            snprintf(v->action, sizeof(v->action), "advise only");
        } else if (now - last_self_restart_ns < 5000000000ull && last_self_restart_ns) {
            snprintf(v->action, sizeof(v->action), "restart suppressed (one per 5 s)");
        } else if (kill(v->culprit_pid, SIGKILL) == 0) {
            last_self_restart_ns = now;
            /* the killed process died mid-job; its slot is reset when the new one registers */
            __atomic_store_n(&g.shm->tasks[v->task].in_job, 0, __ATOMIC_RELEASE);
            snprintf(v->action, sizeof(v->action),
                     "restarted %s (pid %d) via the supervisor: a fresh process clears the corrupted state",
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
    if (!strncmp(v->action, "capped", 6) || !strncmp(v->action, "boosted", 7) ||
        !strncmp(v->action, "restarted", 9) || !strncmp(v->action, "reordered", 9))
        follow_up(v);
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
        check_follow_ups(now);
        pthread_mutex_unlock(&act_lock);
    }
    return NULL;
}
