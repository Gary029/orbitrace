/*
 * P1 - critical tasks are never contained (only a stuck critical task is restarted).
 * From an ARBITRARY action/follow-up table (m_havoc_tables: any held actions, any
 * timestamps) and a nondeterministic task registry and thread states, run K steps (each
 * an actuate() of a nondeterministic verdict, or an undo_all()) and check every
 * SchedSet/kill that actuate() makes on a thread whose pid belongs to a task registered
 * critical (active == 1 && critical). Because the start table is arbitrary, the result
 * holds for these calls after any earlier history, not only after K calls. Default K = 1:
 * every check is about a single actuate() call, so one call from an arbitrary table
 * covers every call of any sequence (K = 2 did not finish within 50 min in CBMC 5.12):
 *   P1a  it is killed only to restart a task stuck mid-job (hung or runaway) when the
 *        culprit IS that late task's own process (it is already not doing its job);
 *   P1b  it never gets a SCHED_SPORADIC budget and is never priority-boosted (SCHED_FIFO
 *        change): any SchedSet on it comes from the rate-monotonic reorder only
 *        (cause == CAUSE_CPU_HOG && rm_fix);
 *   P1c  that reorder keeps the thread's policy;
 *   P1d  that reorder strictly lowers the thread's priority.
 * Build variants: -DM_BLAME_CONTRACT (rm_prio < culprit_prio as blame.c computes it),
 * -DM_BLAME_FRESH (and the culprit's priority is unchanged since blame's snapshot).
 */
#include "model.c"

#ifndef K
#define K 1
#endif

int main(void)
{
    m_init_world();
    m_havoc_tables();
    g.advise_only = 0;
    for (int k = 0; k < K; k++) {
        if (nondet_int()) {
            m_actuate(m_new_verdict());
        } else {
            m_undo_all();
        }
    }
    for (int i = 0; i < m_nlog; i++) {
        m_event_t *e = &m_log[i];
        if (e->phase != M_PH_ACTUATE || !m_critical_pid(e->pid)) continue;
        __CPROVER_assert(e->kind != M_EV_KILL || e->v_self,
                         "P1a: a critical task's process is killed only to restart that stuck task itself");
        if (e->kind == M_EV_SCHEDSET) {
            __CPROVER_assert(e->v_cause == CAUSE_CPU_HOG && e->v_rm_fix,
                             "P1b: only the rate-monotonic reorder touches a critical thread");
            __CPROVER_assert(!(e->policy == SCHED_SPORADIC && e->budget_ns > 0),
                             "P1b: no SCHED_SPORADIC budget on a critical thread");
            __CPROVER_assert(e->policy == e->before.policy, "P1c: reorder keeps the critical thread's policy");
            __CPROVER_assert(e->prio < e->before.prio, "P1d: reorder strictly lowers the critical thread's priority");
        }
    }
    return 0;
}
