/*
 * blame.c - F3 Blame. When a task is at risk, sample what its thread is doing every
 * 500 us for 20 ms and follow each wait to the thread behind it:
 *   READY                -> CPU hog: the busiest thread at equal or higher priority
 *   REPLY/SEND to server -> walk on from the server's busy thread
 *   MUTEX/SEM            -> walk on from the lock holder (liborbitrace registry)
 *   holder READY         -> priority inversion: holder starved by a middle thread
 *   server asleep/busy   -> slow server
 *   RUNNING, CPU/job up  -> self drift
 *   stuck mid-job (>10x its normal response), no wait chain:
 *       ~no CPU             -> hung     (corrupted state, e.g. a radiation upset)
 *       most of the CPU     -> runaway  (a job that never ends)
 */
#include "orbitraced.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <sys/procfs.h>
#include <sys/states.h>
#include <time.h>

#define SAMPLES      40
#define SAMPLE_US    500

const char *const cause_names[CAUSE_COUNT] = {
    "unknown", "cpu_hog", "priority_inversion", "slow_server", "lock_holder", "self_drift",
    "platform_stall", "hung", "runaway"
};

/* The longest platform stall that ended inside [from, to], or 0. */
static uint64_t stall_in(uint64_t from, uint64_t to, uint64_t *end)
{
    uint64_t best = 0;
    pthread_mutex_lock(&g.lock);
    int n = g.nstall < OTD_STALLS ? g.nstall : OTD_STALLS;
    for (int i = 0; i < n; i++)
        if (g.stall_end_ns[i] >= from && g.stall_end_ns[i] <= to && g.stall_len_ns[i] > best) {
            best = g.stall_len_ns[i];
            *end = g.stall_end_ns[i];
        }
    pthread_mutex_unlock(&g.lock);
    return best;
}

static const char *state_name(int s)
{
    switch (s) {
    case STATE_RUNNING: return "RUNNING";   case STATE_READY: return "READY";
    case STATE_SEND: return "SEND";         case STATE_RECEIVE: return "RECEIVE";
    case STATE_REPLY: return "REPLY";       case STATE_NANOSLEEP: return "NANOSLEEP";
    case STATE_MUTEX: return "MUTEX";       case STATE_CONDVAR: return "CONDVAR";
    case STATE_SEM: return "SEM";           case STATE_JOIN: return "JOIN";
    case STATE_SIGWAITINFO: return "SIGWAITINFO";
    default: return "OTHER";
    }
}

typedef struct {
    int  kind;            /* cause guess for this sample, or -1 = task idle, -2 = running */
    int  pid, tid;        /* culprit (or starved leaf, for cpu_hog/inversion) */
    int  leaf_prio;       /* real priority of the starved leaf */
    int  lock;            /* lock id on the path, -1 if none */
    int  nchain;
    char chain[OTD_CHAIN][OTD_TXT];
} cand_t;

static int find_lock_waited(int pid, int tid)
{
    for (int i = 0; i < OT_MAX_LOCKS; i++) {
        ot_lock_t *l = &g.shm->locks[i];
        if (l->active != 1) continue;
        for (int w = 0; w < OT_MAX_WAITERS; w++)
            if (l->waiter_pid[w] == pid && l->waiter_tid[w] == tid) return i;
    }
    return -1;
}

/* The server thread that is handling a request (not waiting in MsgReceive). */
static int server_busy_thread(int pid, thr_t *out)
{
    for (int tid = 1; tid < 64; tid++) {
        thr_t t;
        if (thr_status(pid, tid, &t, NULL) == -1) continue;
        if (t.state != STATE_RECEIVE && t.state != STATE_DEAD) { *out = t; return 0; }
    }
    return -1;
}

static void push(cand_t *c, const char *fmt, const char *a, const char *b)
{
    if (c->nchain >= OTD_CHAIN) return;
    snprintf(c->chain[c->nchain++], OTD_TXT, fmt, a, b);
}

/* Follow waits from (pid,tid) to the thread that is the reason for the delay. */
static void walk(int pid, int tid, cand_t *c, int depth, int via_server, int via_lock)
{
    procfs_status st;
    thr_t t;
    char me[OT_NAME_LEN], other[OT_NAME_LEN];
    if (depth > 4 || thr_status(pid, tid, &t, &st) == -1) { c->kind = CAUSE_UNKNOWN; return; }
    thr_label(pid, tid, me, sizeof(me));

    switch (t.state) {
    case STATE_READY:
        /* Ready but not running: starved of CPU. */
        c->pid = pid; c->tid = tid; c->leaf_prio = t.real_prio;
        if (depth == 0) {
            c->kind = CAUSE_CPU_HOG;
            push(c, "%s is READY but not running%s", me, "");
        } else if (via_lock) {
            c->kind = CAUSE_PRIORITY_INVERSION;
            char p[16]; snprintf(p, sizeof(p), "%d", t.real_prio);
            push(c, "holder %s (prio %s) is READY but starved of CPU", me, p);
        } else {
            c->kind = CAUSE_CPU_HOG;
            push(c, "server thread %s is READY but starved of CPU%s", me, "");
        }
        return;
    case STATE_RUNNING:
        c->pid = pid; c->tid = tid;
        if (depth == 0) { c->kind = -2; return; }
        c->kind = via_lock ? CAUSE_LOCK_HOLDER : CAUSE_SLOW_SERVER;
        push(c, via_lock ? "holder %s is running with the lock held%s"
                         : "server thread %s is busy running%s", me, "");
        return;
    case STATE_RECEIVE:
        if (depth == 0) { c->kind = -1; return; }  /* task idle between jobs */
        c->kind = CAUSE_UNKNOWN;
        return;
    case STATE_SEND:
    case STATE_REPLY: {
        int spid = (int)st.blocked.connect.pid;
        thr_t s;
        proc_name(spid, other, sizeof(other));
        push(c, "%s is blocked in MsgSend to %s", me, other);
        if (server_busy_thread(spid, &s) == -1) { c->kind = CAUSE_SLOW_SERVER; c->pid = spid; c->tid = 1; return; }
        walk(s.pid, s.tid, c, depth + 1, 1, via_lock);
        return;
    }
    case STATE_MUTEX:
    case STATE_SEM:
    case STATE_CONDVAR: {
        int lk = find_lock_waited(pid, tid);
        if (lk < 0) { c->kind = CAUSE_UNKNOWN; push(c, "%s waits on an unregistered %s", me, state_name(t.state)); return; }
        ot_lock_t *l = &g.shm->locks[lk];
        int hp = l->holder_pid, ht = l->holder_tid;
        c->lock = lk;
        if (!hp) { c->kind = CAUSE_UNKNOWN; return; }
        thr_label(hp, ht, other, sizeof(other));
        char tmp[OTD_TXT];
        snprintf(tmp, sizeof(tmp), "%s waits on lock %s held by", me, l->name);
        push(c, "%s %s", tmp, other);
        walk(hp, ht, c, depth + 1, via_server, 1);
        return;
    }
    default:
        /* Blocked on something else (sleep, I/O): the delay is this thread's own wait. */
        c->pid = pid; c->tid = tid;
        c->kind = depth == 0 ? CAUSE_UNKNOWN : (via_lock ? CAUSE_LOCK_HOLDER : CAUSE_SLOW_SERVER);
        push(c, "%s is blocked in %s", me, state_name(t.state));
        return;
    }
}

static const thr_t *snap_find(const snap_t *s, int pid, int tid)
{
    for (int i = 0; i < s->n; i++)
        if (s->t[i].pid == pid && s->t[i].tid == tid) return &s->t[i];
    return NULL;
}

/* Busiest thread in the window with priority >= min_prio, excluding some threads. */
static const thr_t *busiest(const snap_t *a, const snap_t *b, int min_prio, int ex_pid, int ex_tid,
                            int ex2_pid, uint64_t *delta_out)
{
    const thr_t *best = NULL;
    uint64_t bestd = 0;
    for (int i = 0; i < b->n; i++) {
        const thr_t *t = &b->t[i];
        if (t->pid == g.my_pid || (t->pid == ex_pid && t->tid == ex_tid) || t->pid == ex2_pid) continue;
        if (t->real_prio < min_prio && t->prio < min_prio) continue;
        const thr_t *o = snap_find(a, t->pid, t->tid);
        uint64_t d = o && t->cpu_ns > o->cpu_ns ? t->cpu_ns - o->cpu_ns : 0;
        if (d > bestd) { bestd = d; best = t; }
    }
    *delta_out = bestd;
    return best;
}

static snap_t snap_a, snap_b;

/* Rate-monotonic check (Liu & Layland 1973): among periodic tasks, the shorter period
 * should get the higher priority. If the CPU hog is itself a registered periodic task
 * with a LONGER period than the task it starved, yet a higher priority, the hog is a
 * configuration mistake rather than a misbehaving thread: the fix is to reorder, not cap. */
static void rm_check(verdict_t *v, int victim, int victim_prio)
{
    uint64_t vp = g.tasks[victim].period_ns;
    for (int i = 0; i < OT_MAX_TASKS; i++) {
        task_state_t *t = &g.tasks[i];
        if (!t->active || t->pid != v->culprit_pid || t->tid != v->culprit_tid) continue;
        if (t->period_ns > vp && v->culprit_prio > victim_prio) {
            v->rm_fix = 1;
            v->rm_prio = victim_prio - 5 > 1 ? victim_prio - 5 : 1;
            if (v->nchain < OTD_CHAIN)
                snprintf(v->chain[v->nchain++], OTD_TXT,
                         "rate-monotonic order broken: %s (period %.0f ms, prio %d) outranks %s (period %.0f ms, prio %d)",
                         t->name, t->period_ns / 1e6, v->culprit_prio, g.tasks[victim].name, vp / 1e6, victim_prio);
        }
        return;
    }
}

static void investigate(int idx, uint64_t detect_ns, const char *reason)
{
    task_state_t *ts = &g.tasks[idx];
    int pid, tid;
    double dl_ms, run_recent, b_run, b_resp;
    int drift_ok;
    pthread_mutex_lock(&g.lock);
    pid = ts->pid; tid = ts->tid; dl_ms = ts->deadline_ns / 1e6;
    run_recent = task_run_recent(ts, 10); b_run = ts->b_run_mean; drift_ok = ts->drift_ok;
    b_resp = ts->ever_baselined ? ts->b_resp_mean : 0;
    pthread_mutex_unlock(&g.lock);

    /* The process is gone (restarted, or exited): its slot may still say "mid-job" until the
     * new process registers, but there is nothing left to investigate. */
    if (pid > 0 && kill(pid, 0) == -1 && errno == ESRCH) return;

    thr_t self;
    int task_prio = thr_status(pid, tid, &self, NULL) == 0 ? self.real_prio : 0;

    snap_take(&snap_a);
    uint64_t w0 = ot_now_ns();
    cand_t cands[SAMPLES];
    int nc = 0;
    for (int s = 0; s < SAMPLES; s++) {
        cand_t c;
        memset(&c, 0, sizeof(c));
        c.lock = -1;
        walk(pid, tid, &c, 0, 0, 0);
        if (c.kind != -1) cands[nc++] = c;
        struct timespec d = { 0, SAMPLE_US * 1000L };
        nanosleep(&d, NULL);
    }
    snap_take(&snap_b);
    uint64_t window = ot_now_ns() - w0;

    /* How late the task is: the job still in flight counts from its release. */
    double inflight_ms = 0;
    ot_task_t *sht = &g.shm->tasks[idx];
    uint64_t tnow = ot_now_ns(), hd = __atomic_load_n(&sht->head, __ATOMIC_ACQUIRE);
    uint64_t cur_rel = __atomic_load_n(&sht->cur_release_ns, __ATOMIC_ACQUIRE);
    int in_job = __atomic_load_n(&sht->in_job, __ATOMIC_ACQUIRE) != 0;
    if (in_job) {
        if (tnow > cur_rel) inflight_ms = (double)(tnow - cur_rel) / 1e6;   /* no unsigned wrap */
    } else if (hd > 0) {
        /* not started yet: late since the release that should have come */
        uint64_t due = sht->ring[(hd - 1) % OT_RING].release_ns + sht->period_ns;
        if (tnow > due) inflight_ms = (double)(tnow - due) / 1e6;
    }

    /* Majority over the samples, keyed by (cause, culprit). Running samples count for drift. */
    int best = -1, bestn = 0, running = 0;
    for (int i = 0; i < nc; i++) {
        if (cands[i].kind == -2) { running++; continue; }
        int n = 0;
        for (int j = 0; j < nc; j++)
            if (cands[j].kind == cands[i].kind && cands[j].pid == cands[i].pid && cands[j].tid == cands[i].tid) n++;
        if (n > bestn) { bestn = n; best = i; }
    }

    verdict_t v;
    memset(&v, 0, sizeof(v));
    v.task = idx;
    snprintf(v.late_task, sizeof(v.late_task), "%s", ts->name);
    v.detect_ns = detect_ns;
    v.deadline_ms = dl_ms;
    {
        uint32_t m = __atomic_load_n(&g.shm->mode.mode, __ATOMIC_ACQUIRE);
        if (m < OT_MAX_MODES) snprintf(v.mode, sizeof(v.mode), "%s%s", g.shm->mode.names[m],
                                       g.shm->mode.power == 1 ? "/ecl" : "");
    }
    snprintf(v.reason, sizeof(v.reason), "%s", reason);
    v.samples = nc;
    {
        double p50, p95, max, last;
        pthread_mutex_lock(&g.lock);
        task_stats(ts, &p50, &p95, &max, &last);
        pthread_mutex_unlock(&g.lock);
        v.late_ms = inflight_ms > last ? inflight_ms : last;
    }

    /* The late task's own CPU share over the sampling window. */
    double self_pct = 0;
    {
        const thr_t *sa = snap_find(&snap_a, pid, tid), *sb = snap_find(&snap_b, pid, tid);
        if (sa && sb && sb->cpu_ns > sa->cpu_ns && window) self_pct = 100.0 * (sb->cpu_ns - sa->cpu_ns) / window;
    }
    /* Stuck mid-job: one job in flight for over 10x the task's normal response time and at
     * least half its deadline. Growth (drift) tops out far below that; a fault elsewhere
     * leaves a wait chain to follow, which takes precedence for a task using no CPU. */
    int stuck = in_job && b_resp > 0 && inflight_ms >= 10.0 * b_resp && inflight_ms >= 0.5 * dl_ms;
    int no_chain = best < 0 || cands[best].kind == CAUSE_UNKNOWN;
    /* Within 2 s of a supervised restart a client may still be reconnecting to the new
     * server process (a short sleep, mid-job): that wait is ours, not a hung task. Seen in
     * campaign 20261230: attitude_ctl was called hung and restarted right after bus_server. */
    uint64_t lr = actuate_last_restart_ns();
    int after_restart = lr && ot_now_ns() - lr < 2000000000ull;

    /* Self drift only when the sampler confirmed a sustained, still-rising climb. A late task
     * that is merely running, with no confirmed drift, has no culprit: unless the deadline
     * was actually missed, that is a transient (host noise) and is dropped below. */
    if (running > bestn && drift_ok) {
        v.cause = CAUSE_SELF_DRIFT;
        v.agree = running;
        snprintf(v.culprit, sizeof(v.culprit), "%s", ts->name);
        v.culprit_pid = pid; v.culprit_tid = tid; v.culprit_prio = task_prio;
        snprintf(v.chain[v.nchain++], OTD_TXT, "%s spends its time running, not waiting", ts->name);
        snprintf(v.chain[v.nchain++], OTD_TXT, "its CPU time per job rose from %.2f ms to %.2f ms", b_run, run_recent);
    } else if (stuck && self_pct >= 50.0) {
        v.cause = CAUSE_RUNAWAY;
        v.agree = nc;
        snprintf(v.culprit, sizeof(v.culprit), "%s", ts->name);
        v.culprit_pid = pid; v.culprit_tid = tid; v.culprit_prio = task_prio;
        v.culprit_cpu_pct = self_pct;
        snprintf(v.chain[v.nchain++], OTD_TXT, "%s has been inside one job for %.0f ms; its jobs normally take %.1f ms",
                 ts->name, inflight_ms, b_resp);
        snprintf(v.chain[v.nchain++], OTD_TXT, "it used %.0f%% of the CPU while sampled and never finished the job", self_pct);
        snprintf(v.chain[v.nchain++], OTD_TXT, "a job that never ends: a corrupted loop bound or state, as a radiation upset causes");
    } else if (stuck && self_pct < 5.0 && running == 0 && no_chain && after_restart) {
        return;                                          /* reconnecting after our own restart */
    } else if (stuck && self_pct < 5.0 && running == 0 && no_chain) {
        v.cause = CAUSE_HUNG;
        v.agree = nc;
        snprintf(v.culprit, sizeof(v.culprit), "%s", ts->name);
        v.culprit_pid = pid; v.culprit_tid = tid; v.culprit_prio = task_prio;
        snprintf(v.chain[v.nchain++], OTD_TXT, "%s has been inside one job for %.0f ms; its jobs normally take %.1f ms",
                 ts->name, inflight_ms, b_resp);
        if (best >= 0 && cands[best].nchain) snprintf(v.chain[v.nchain++], OTD_TXT, "%s", cands[best].chain[0]);
        snprintf(v.chain[v.nchain++], OTD_TXT, "it used %.1f%% of the CPU and no registered thread holds what it waits for", self_pct);
        snprintf(v.chain[v.nchain++], OTD_TXT, "stuck waiting on nothing that will come: corrupted state, as a radiation upset causes");
    } else if (running > bestn) {
        v.cause = CAUSE_UNKNOWN;
        v.agree = running;
        snprintf(v.chain[v.nchain++], OTD_TXT, "%s was running its own code in %d of %d samples", ts->name, running, nc);
        snprintf(v.chain[v.nchain++], OTD_TXT, "its CPU time per job is not drifting (%.2f ms against %.2f ms)", run_recent, b_run);
    } else if (best >= 0) {
        cand_t *c = &cands[best];
        v.cause = c->kind;
        v.agree = bestn;
        v.nchain = c->nchain;
        memcpy(v.chain, c->chain, sizeof(v.chain));
        if (c->lock >= 0) snprintf(v.lock, sizeof(v.lock), "%s", g.shm->locks[c->lock].name);
        uint64_t d = 0;
        if (c->kind == CAUSE_CPU_HOG) {
            /* The starved thread is c->pid/tid; the hog is the busiest thread at >= its priority. */
            int minp = c->pid == pid ? task_prio : c->leaf_prio;
            const thr_t *h = busiest(&snap_a, &snap_b, minp, c->pid, c->tid, 0, &d);
            if (h && 100.0 * d / window < 10.0) {
                /* Nothing used a real share of the CPU: the evidence is too weak. */
                v.cause = CAUSE_UNKNOWN;
                h = NULL;
                if (v.nchain < OTD_CHAIN)
                    snprintf(v.chain[v.nchain++], OTD_TXT, "no thread at or above its priority used 10%% of the window");
            }
            if (h) {
                thr_label(h->pid, h->tid, v.culprit, sizeof(v.culprit));
                v.culprit_pid = h->pid; v.culprit_tid = h->tid; v.culprit_prio = h->real_prio;
                if (v.nchain < OTD_CHAIN)
                    snprintf(v.chain[v.nchain++], OTD_TXT, "%s (prio %d) used %.0f%% of the window",
                             v.culprit, h->real_prio, 100.0 * d / window);
                rm_check(&v, idx, task_prio);
            }
        } else if (c->kind == CAUSE_PRIORITY_INVERSION) {
            /* Culprit = the starved holder; second = the middle-priority thread running instead. */
            thr_label(c->pid, c->tid, v.culprit, sizeof(v.culprit));
            v.culprit_pid = c->pid; v.culprit_tid = c->tid; v.culprit_prio = c->leaf_prio;
            const thr_t *h = busiest(&snap_a, &snap_b, c->leaf_prio + 1, c->pid, c->tid, pid, &d);
            if (h) {
                thr_label(h->pid, h->tid, v.second, sizeof(v.second));
                v.second_pid = h->pid; v.second_tid = h->tid; v.second_prio = h->real_prio;
                if (v.nchain < OTD_CHAIN)
                    snprintf(v.chain[v.nchain++], OTD_TXT, "pre-empted by %s (prio %d), %.0f%% of the window",
                             v.second, h->real_prio, 100.0 * d / window);
            }
        } else {
            thr_label(c->pid, c->tid, v.culprit, sizeof(v.culprit));
            v.culprit_pid = c->pid; v.culprit_tid = c->tid;
            thr_t ct;
            if (thr_status(c->pid, c->tid, &ct, NULL) == 0) v.culprit_prio = ct.real_prio;
        }
        v.culprit_cpu_pct = 100.0 * d / window;
    } else {
        v.cause = CAUSE_UNKNOWN;
        snprintf(v.chain[v.nchain++], OTD_TXT, "no consistent wait chain in %d samples", nc);
    }
    v.verdict_ns = ot_now_ns();

    /* No flight thread explains it, but orbitraced's own sampler on the other CPU was held
     * off at the same moment: the machine stalled, not the software. */
    if (v.cause == CAUSE_UNKNOWN) {
        uint64_t end = 0, from = detect_ns > 2 * ts->deadline_ns ? detect_ns - 2 * ts->deadline_ns : 0;
        uint64_t len = stall_in(from, v.verdict_ns, &end);
        if (len) {
            v.cause = CAUSE_PLATFORM_STALL;
            v.culprit[0] = 0; v.culprit_pid = v.culprit_tid = v.culprit_prio = 0;   /* no thread to blame */
            v.nchain = 0;
            snprintf(v.chain[v.nchain++], OTD_TXT,
                     "orbitraced's 2 ms sampler on CPU 0 was also held off for %.1f ms at the same moment",
                     len / 1e6);
            snprintf(v.chain[v.nchain++], OTD_TXT,
                     "both CPUs lost the time: a hypervisor or firmware stall, not a flight task");
            v.agree = v.samples;
        }
    }

    /* Weak evidence (few samples agree) is not a verdict; neither is an unexplained
     * risk that never became a miss. */
    int weak = v.cause != CAUSE_SELF_DRIFT && v.cause != CAUSE_PLATFORM_STALL &&
               v.cause != CAUSE_HUNG && v.cause != CAUSE_RUNAWAY &&
               (v.agree < 3 || v.agree * 10 < v.samples * 4);
    if (g.verbose) {
        printf("orbitraced: t=%.3f investigated %s (%s): %s/%s agree %d/%d running %d late %.1f ms%s\n",
               v.verdict_ns / 1e9, v.late_task, reason, cause_names[v.cause], v.culprit, v.agree,
               v.samples, running, v.late_ms, weak ? " [weak]" : "");
        fflush(stdout);
    }
    if (weak && v.cause != CAUSE_UNKNOWN) v.cause = CAUSE_UNKNOWN;
    if (pid > 0 && kill(pid, 0) == -1 && errno == ESRCH) return;   /* died while sampled */
    if ((v.cause == CAUSE_UNKNOWN || v.cause == CAUSE_PLATFORM_STALL) && v.late_ms <= v.deadline_ms) return;

    /* The same task, cause and culprit (by name: a restart changes the pid) within 6 s
     * is the same incident still going on. */
    /* Remembered per task, so findings on two tasks interleaving do not defeat it. */
    static int last_cause[OT_MAX_TASKS] = { [0 ... OT_MAX_TASKS - 1] = -1 };
    static char last_culprit[OT_MAX_TASKS][OT_NAME_LEN];
    static uint64_t last_ns[OT_MAX_TASKS];
    if (v.cause == last_cause[idx] && strcmp(v.culprit, last_culprit[idx]) == 0 &&
        v.verdict_ns - last_ns[idx] < 6000000000ull) {
        last_ns[idx] = v.verdict_ns;
        return;
    }
    last_cause[idx] = v.cause;
    snprintf(last_culprit[idx], OT_NAME_LEN, "%s", v.culprit);
    last_ns[idx] = v.verdict_ns;

    pthread_mutex_lock(&g.lock);
    v.incident = ++g.incidents;
    pthread_mutex_unlock(&g.lock);

    actuate(&v);
    report_verdict(&v);
}

void *blamer_main(void *arg)
{
    (void)arg;
    ot_set_prio(SCHED_FIFO, 59);
    for (;;) {
        pthread_mutex_lock(&g.lock);
        while (!g.blame_busy) pthread_cond_wait(&g.blame_cv, &g.lock);
        int idx = g.blame_task;
        uint64_t det = g.blame_detect_ns;
        char reason[48];
        snprintf(reason, sizeof(reason), "%s", g.blame_reason);
        pthread_mutex_unlock(&g.lock);

        investigate(idx, det, reason);

        pthread_mutex_lock(&g.lock);
        g.blame_busy = 0;
        pthread_mutex_unlock(&g.lock);
    }
    return NULL;
}
