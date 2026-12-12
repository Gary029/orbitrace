/*
 * P4 - every applied action is undone by undo_all().
 * From an empty action table, K steps of actuate(any verdict) | undo_all(), then a final
 * undo_all(). For each modelled thread whose scheduling actuate() changed (a successful
 * SchedSet), track the state it had before the first change.
 *   P4a  (call level) undo_all() then calls SchedSet on that thread with exactly the saved
 *        original policy and priority, and no restore call uses other values;
 *   P4b  (state level, build with -DM_RESTORE_OK: restore SchedSet always succeeds) the
 *        thread ends with its original policy and priority;
 *   P4c  (state level, same build) a thread that was originally SCHED_SPORADIC also gets
 *        its original sporadic budget back.
 */
#include "model.c"

#ifndef K
#define K 3
#endif

static int pend[M_NPID + 1][M_NTID + 1];
static m_sched_t porig[M_NPID + 1][M_NTID + 1];

static void track(int from)
{
    for (int i = from; i < m_nlog; i++) {
        m_event_t *e = &m_log[i];
        if (e->kind != M_EV_SCHEDSET || !M_IN_DOMAIN(e->pid, e->tid)) continue;
        if (e->phase == M_PH_ACTUATE) {
            if (e->ok && !pend[e->pid][e->tid]) { pend[e->pid][e->tid] = 1; porig[e->pid][e->tid] = e->before; }
        } else if (e->phase == M_PH_UNDO && pend[e->pid][e->tid]) {
            __CPROVER_assert(e->policy == porig[e->pid][e->tid].policy && e->prio == porig[e->pid][e->tid].prio,
                             "P4a: restore uses the saved original policy and priority");
            pend[e->pid][e->tid] = 0;
        }
    }
}

int main(void)
{
    m_init_world();
    g.advise_only = 0;
    int seen = 0;
    for (int k = 0; k < K; k++) {
        if (nondet_int()) {
            m_actuate(m_new_verdict());
        } else {
#ifdef M_RESTORE_OK
            m_sched_always_ok = 1;
#endif
            m_undo_all();
            m_sched_always_ok = 0;
        }
        track(seen); seen = m_nlog;
    }
#ifdef M_RESTORE_OK
    m_sched_always_ok = 1;
#endif
    m_undo_all();
    track(seen);
    for (int p = 1; p <= M_NPID; p++)
        for (int t = 1; t <= M_NTID; t++) {
            __CPROVER_assert(!pend[p][t], "P4a: every changed thread had a restore SchedSet in undo_all");
#ifdef M_RESTORE_OK
            __CPROVER_assert(m_sys[p][t].policy == m_init[p][t].policy && m_sys[p][t].prio == m_init[p][t].prio,
                             "P4b: after undo_all every thread has its original policy and priority");
            __CPROVER_assert(m_sys[p][t].budget_ns == m_init[p][t].budget_ns,
                             "P4c: after undo_all a sporadic thread has its original budget");
#endif
        }
    return 0;
}
