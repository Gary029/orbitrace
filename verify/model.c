/*
 * model.c - environment model for verifying daemon/actuate.c with CBMC.
 *
 * Each harness does `#include "model.c"` and nothing else from the daemon. This file
 * defines the stubs (QNX kernel calls, libc pieces, the rest of orbitraced), the global
 * g, and then includes the REAL, unmodified ../daemon/actuate.c, so the harness can call
 * actuate(), undo_all(), escalate() and the static helpers directly.
 *
 * System model: threads are (pid, tid) with pid in 1..M_NPID and tid in 1..M_NTID.
 * Each has a scheduling state (policy, priority, sporadic budget). thr_status() reports
 * that state or fails; SchedSet() fails nondeterministically and otherwise sets the
 * state exactly as asked; kill() fails or succeeds nondeterministically. Every
 * SchedSet/kill call is appended to m_log with the state the thread had before the call.
 */
#include <stdint.h>
#include <stddef.h>
#include <pthread.h>
#include <sched.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "orbitraced.h"

/* ---------- CBMC nondeterminism ---------- */
int      nondet_int(void);
unsigned nondet_unsigned(void);
uint64_t nondet_u64(void);
char     nondet_char(void);
long     nondet_long(void);

#define M_NPID 3
#define M_NTID 2
#define M_IN_DOMAIN(p, t) ((p) >= 1 && (p) <= M_NPID && (t) >= 1 && (t) <= M_NTID)

/* ---------- thread scheduling state ---------- */
typedef struct { int policy, prio; long budget_ns; } m_sched_t;
static m_sched_t m_sys[M_NPID + 1][M_NTID + 1];    /* current state */
static m_sched_t m_init[M_NPID + 1][M_NTID + 1];   /* state at model start */

/* ---------- call log ---------- */
enum { M_EV_SCHEDSET = 1, M_EV_KILL = 2 };
enum { M_PH_ACTUATE = 1, M_PH_UNDO = 2, M_PH_OTHER = 3 };
typedef struct {
    int kind, phase, pid, tid, ok;
    int policy, prio; long budget_ns;   /* SchedSet arguments */
    m_sched_t before;                   /* thread state before the call */
    int v_cause, v_rm_fix;              /* verdict being actuated (actuate phase) */
    int v_self;                         /* hung/runaway verdict whose culprit IS the late task */
} m_event_t;
#define M_LOGMAX 24
static m_event_t m_log[M_LOGMAX];
static int m_nlog, m_nschedset, m_nkill;
static int m_phase = M_PH_OTHER;
static int m_v_cause, m_v_rm_fix, m_v_self;
static int m_sched_always_ok;           /* harness switch: SchedSet never fails */

/* The event is built in a local and written to the log once, to keep the formula small. */
static m_event_t m_event(int kind, int pid, int tid)
{
    m_event_t e = { 0 };
    e.kind = kind; e.phase = m_phase; e.pid = pid; e.tid = tid;
    e.v_cause = m_v_cause; e.v_rm_fix = m_v_rm_fix; e.v_self = m_v_self;
    if (M_IN_DOMAIN(pid, tid)) e.before = m_sys[pid][tid];
    return e;
}
static void m_push(const m_event_t *e)
{
    __CPROVER_assert(m_nlog < M_LOGMAX, "model: event log large enough for the bound");
    m_log[m_nlog++] = *e;
}

/* ---------- time: nondeterministic, non-decreasing ---------- */
static uint64_t m_now, m_last_now;
uint64_t ot_now_ns(void)
{
    uint64_t d = nondet_u64();
    __CPROVER_assume(m_now + d >= m_now);       /* CLOCK_MONOTONIC does not wrap */
    m_now += d;
    m_last_now = m_now;
    return m_now;
}

/* ---------- QNX kernel calls ---------- */
int errno;

int SchedSet(int pid, int tid, int policy, const struct sched_param *p)
{
    m_nschedset++;
    m_event_t e = m_event(M_EV_SCHEDSET, pid, tid);
    e.policy = policy;
    e.prio = p->sched_priority;
    e.budget_ns = p->sched_ss_init_budget.tv_sec * 1000000000L + p->sched_ss_init_budget.tv_nsec;
    e.ok = m_sched_always_ok ? 1 : nondet_int() != 0;
    if (!M_IN_DOMAIN(pid, tid)) e.ok = 0;
    m_push(&e);
    if (!e.ok) { errno = nondet_int() ? ESRCH : EPERM; return -1; }
    m_sys[pid][tid].policy = policy;
    m_sys[pid][tid].prio = p->sched_priority;
    m_sys[pid][tid].budget_ns = policy == SCHED_SPORADIC ? e.budget_ns : 0;
    return 0;
}

int kill(int pid, int sig)
{
    m_nkill++;
    m_event_t e = m_event(M_EV_KILL, pid, 0);
    e.ok = nondet_int() != 0;
    (void)sig;
    m_push(&e);
    if (!e.ok) { errno = ESRCH; return -1; }
    return 0;
}

/* SchedGet: the full parameters, sporadic budget included, or fail. */
int SchedGet(int pid, int tid, struct sched_param *p)
{
    if (nondet_int() || !M_IN_DOMAIN(pid, tid)) { errno = ESRCH; return -1; }
    p->sched_priority = m_sys[pid][tid].prio;
    p->sched_ss_init_budget.tv_sec = m_sys[pid][tid].budget_ns / 1000000000L;
    p->sched_ss_init_budget.tv_nsec = m_sys[pid][tid].budget_ns % 1000000000L;
    return m_sys[pid][tid].policy;
}

/* procinfo.c: report the modelled state, or fail (thread gone / no permission). */
int thr_status(int pid, int tid, thr_t *out, void *raw)
{
    (void)raw;
    if (nondet_int()) { errno = ESRCH; return -1; }
    static const thr_t zero;
    *out = zero;
    out->pid = pid; out->tid = tid;
    if (M_IN_DOMAIN(pid, tid)) {
        out->real_prio = m_sys[pid][tid].prio;
        out->prio = m_sys[pid][tid].prio;
        out->policy = m_sys[pid][tid].policy;
    } else {                                   /* a thread outside the modelled set */
        out->real_prio = nondet_int();
        __CPROVER_assume(out->real_prio >= 1 && out->real_prio <= 255);
        out->prio = out->real_prio;
        out->policy = nondet_int();
    }
    return 0;
}

/* ---------- the rest of orbitraced ---------- */
g_t g;
int g_ea_enabled[CAUSE_COUNT];   /* telecmd.c, not compiled here */
/* The shared-memory region is a malloc'd object: CBMC gives it nondeterministic contents,
 * and m_init_world() only constrains the fields actuate.c reads (no big writes). */
static ot_shm_t *m_shmp;
#define m_shm (*m_shmp)
void *malloc(size_t n);
static int m_nreport_escalation;
void report_escalation(int incident, const char *why, int requested)
{ (void)incident; (void)why; (void)requested; m_nreport_escalation++; }
int ot_set_prio(int policy, int prio) { (void)policy; (void)prio; return 0; }
int nanosleep(const struct timespec *a, struct timespec *b) { (void)a; (void)b; return 0; }

/* ---------- pthread: single-threaded model ---------- */
int pthread_mutex_lock(pthread_mutex_t *m)
{
    __CPROVER_assert(!m->locked, "model: mutex not already held (no self-deadlock)");
    m->locked = 1;
    return 0;
}
int pthread_mutex_unlock(pthread_mutex_t *m)
{
    __CPROVER_assert(m->locked, "model: unlock of a held mutex");
    m->locked = 0;
    return 0;
}

/* ---------- libc ----------
 * snprintf copies the literal prefix of the format (up to the first '%', at most
 * M_FMT_PREFIX chars) and NUL-terminates within n. That keeps actuate()'s
 * strncmp(v->action, "capped"/"boosted"/"restarted"/"reordered") decisions exact,
 * but the formatted arguments themselves are NOT modelled or checked. */
#define M_FMT_PREFIX 12
int snprintf(char *buf, size_t n, const char *fmt, ...)
{
    size_t i = 0;
    if (n == 0) return 0;
    for (; i < M_FMT_PREFIX && i + 1 < n && fmt[i] && fmt[i] != '%'; i++) buf[i] = fmt[i];
    buf[i] = 0;
    return (int)i;
}
int printf(const char *fmt, ...) { (void)fmt; return 0; }
FILE *stdout;
int fflush(FILE *f) { (void)f; return 0; }
char *strerror(int e) { (void)e; return "error"; }
/* Only used to match v->lock to a registered lock name; that index (a->lock) is read only
 * by undo_main. Over-approximated as an arbitrary comparison result. */
int strcmp(const char *a, const char *b) { (void)a; (void)b; return nondet_int(); }

/* ---------- the code under verification, unmodified ---------- */
#include "../daemon/actuate.c"

/* memset. CBMC 5.12's built-in memset model zeroed the WHOLE enclosing object when called
 * on a struct member through a pointer (memset(&a->orig, 0, ...) in save_sched also
 * cleared a->pid and a->tid), which produced spurious counterexamples. This replacement
 * has the same effect for every memset actuate.c makes (c == 0 on a whole action_t or
 * a whole struct sched_param), written as one typed store each, which also keeps the
 * formula small when the pointer can target any of the 16 action slots. Any other call
 * falls back to a byte loop (unwound by run.sh as memset.0). */
void *memset(void *s, int c, size_t n)
{
    static const action_t zero_action;
    static const struct sched_param zero_param;
    if (c == 0 && n == sizeof(action_t)) { *(action_t *)s = zero_action; return s; }
    if (c == 0 && n == sizeof(struct sched_param)) { *(struct sched_param *)s = zero_param; return s; }
    unsigned char *p = s;
    for (size_t i = 0; i < n; i++) p[i] = (unsigned char)c;
    return s;
}

/* ---------- shared harness helpers ---------- */
static int m_critical_pid(int pid)            /* the property's own definition */
{
    for (int i = 0; i < OT_MAX_TASKS; i++)
        if (m_shm.tasks[i].active == 1 && m_shm.tasks[i].pid == pid && m_shm.tasks[i].critical)
            return 1;
    return 0;
}

static void m_init_world(void)
{
    m_shmp = malloc(sizeof(ot_shm_t));
    g.shm = m_shmp;
    /* task registry: some tasks registered (active 1; 2 = registration in progress),
     * some critical, pids from the small domain (so several tasks may share a process and
     * critical/non-critical tasks may share a pid) */
    for (int i = 0; i < OT_MAX_TASKS; i++) {
        __CPROVER_assume(m_shm.tasks[i].active <= 2);
        __CPROVER_assume(m_shm.tasks[i].pid >= 0 && m_shm.tasks[i].pid <= M_NPID);
        __CPROVER_assume(m_shm.tasks[i].critical <= 1);
        /* the daemon's own view of each task's process (g.tasks), also from the domain */
        g.tasks[i].pid = nondet_int();
        __CPROVER_assume(g.tasks[i].pid >= 0 && g.tasks[i].pid <= M_NPID);
    }
    /* PUS ST[19] event-action table: any mix of responses enabled or disabled by the ground */
    for (int c = 0; c < CAUSE_COUNT; c++) g_ea_enabled[c] = nondet_int() != 0;
    /* mission modes: lock table, names and request counter stay arbitrary */
    __CPROVER_assume(m_shm.mode.mode < OT_MAX_MODES && m_shm.mode.safe_mode < OT_MAX_MODES);
    /* thread scheduling states */
    for (int p = 1; p <= M_NPID; p++)
        for (int t = 1; t <= M_NTID; t++) {
            m_sys[p][t].policy = nondet_int();
            __CPROVER_assume(m_sys[p][t].policy >= SCHED_FIFO && m_sys[p][t].policy <= SCHED_SPORADIC);
            m_sys[p][t].prio = nondet_int();
            __CPROVER_assume(m_sys[p][t].prio >= 1 && m_sys[p][t].prio <= 255);
            m_sys[p][t].budget_ns = 0;
            if (m_sys[p][t].policy == SCHED_SPORADIC) {
                m_sys[p][t].budget_ns = nondet_long();
                __CPROVER_assume(m_sys[p][t].budget_ns > 0 && m_sys[p][t].budget_ns <= 1000000000L);
            }
            m_init[p][t] = m_sys[p][t];
        }
    m_now = nondet_u64();
}

/* A verdict as blame.c could produce it: any cause, culprit in the modelled domain
 * (or culprit_pid <= 0 = none found), task index valid (blame.c only produces indices of
 * g.tasks; actuate.c relies on that and does not check it). */
static verdict_t *m_new_verdict(void)
{
    verdict_t *v = malloc(sizeof(verdict_t));    /* nondeterministic contents */
    __CPROVER_assume(v->task >= 0 && v->task < OT_MAX_TASKS);
    __CPROVER_assume(v->cause >= 0 && v->cause < CAUSE_COUNT);
    __CPROVER_assume(v->culprit_pid >= -1 && v->culprit_pid <= M_NPID);
    __CPROVER_assume(v->culprit_tid >= 1 && v->culprit_tid <= M_NTID);
    __CPROVER_assume(v->culprit_prio >= 1 && v->culprit_prio <= 255);
    __CPROVER_assume(v->rm_prio >= 1 && v->rm_prio <= 255);
#ifdef M_BLAME_CONTRACT
    /* blame.c rm_check(): rm_fix only when culprit_prio > victim_prio, and
     * rm_prio = max(victim_prio - 5, 1), hence rm_prio < culprit_prio (snapshot value). */
    if (v->rm_fix) __CPROVER_assume(v->rm_prio < v->culprit_prio);
#endif
#ifdef M_BLAME_FRESH
    /* additionally: the culprit's priority has not changed since blame's snapshot */
    if (v->culprit_pid >= 1) __CPROVER_assume(v->culprit_prio == m_sys[v->culprit_pid][v->culprit_tid].prio);
#endif
    m_v_cause = v->cause; m_v_rm_fix = v->rm_fix != 0;
    m_v_self = (v->cause == CAUSE_HUNG || v->cause == CAUSE_RUNAWAY) && v->culprit_pid >= 1 &&
               g.tasks[v->task].pid == v->culprit_pid;
    return v;
}

static void m_actuate(verdict_t *v)  { m_phase = M_PH_ACTUATE; actuate(v);  m_phase = M_PH_OTHER; }
static int  m_undo_all(void)         { m_phase = M_PH_UNDO; int n = undo_all(); m_phase = M_PH_OTHER; return n; }

/* invariant: at most one held action per (pid, tid) */
static int m_one_action_per_thread(void)
{
    for (int i = 0; i < MAX_ACTIONS; i++)
        for (int j = i + 1; j < MAX_ACTIONS; j++)
            if (acts[i].used && acts[j].used && acts[i].pid == acts[j].pid && acts[i].tid == acts[j].tid)
                return 0;
    return 1;
}

/* Arbitrary action/follow-up tables, as any earlier history could have left them:
 * held actions on modelled threads with the one-action-per-thread invariant, follow-ups
 * of valid task indices, any rate-limiter timestamps not in the future. Reachable states
 * satisfy these assumptions, so a property shown for one call from here holds for that
 * call after ANY earlier sequence of calls (an inductive, not only bounded, argument). */
static void m_havoc_tables(void)
{
    for (int i = 0; i < MAX_ACTIONS; i++) {
        acts[i].used = nondet_int() != 0;
        acts[i].kind = nondet_int();
        acts[i].pid = nondet_int();
        acts[i].tid = nondet_int();
        __CPROVER_assume(M_IN_DOMAIN(acts[i].pid, acts[i].tid));
        acts[i].lock = nondet_int();
        __CPROVER_assume(acts[i].lock >= -1 && acts[i].lock < OT_MAX_LOCKS);
        acts[i].orig_policy = nondet_int();
        acts[i].orig.sched_priority = nondet_int();
        acts[i].until_ns = nondet_u64();
    }
    __CPROVER_assume(m_one_action_per_thread());
    for (int i = 0; i < 8; i++) {
        follows[i].used = nondet_int() != 0;
        follows[i].task = nondet_int();
        __CPROVER_assume(follows[i].task >= 0 && follows[i].task < OT_MAX_TASKS);
        follows[i].incident = nondet_int();
        follows[i].misses0 = nondet_u64();   /* with misses == 0 this makes "more" arbitrary */
        follows[i].t0 = nondet_u64();
    }
    last_restart_ns = nondet_u64();
    last_escalation_ns = nondet_u64();
    escalated_before = nondet_int() != 0;
    __CPROVER_assume(last_restart_ns <= m_now && last_escalation_ns <= m_now);
}
