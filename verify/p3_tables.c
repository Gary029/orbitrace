/*
 * P3 - memory safety of the action and follow-up tables, and one action per thread.
 * Starts from ARBITRARY table contents (acts[] with the one-action-per-thread invariant,
 * follows[] with any used flags/times/miss baselines, any stall count), then runs K
 * nondeterministic steps: actuate(any verdict) | undo_all() | check_follow_ups(now) |
 * escalate(). Run with --bounds-check --pointer-check (and signed-overflow, div-by-zero).
 * Because the start state is arbitrary (only the invariant assumed), "invariant holds
 * after each step" is an inductive argument for that invariant, not only a bounded one.
 * Assumption kept from blame.c: verdict.task indexes g.tasks (0..OT_MAX_TASKS-1).
 */
#include "model.c"

#ifndef K
#define K 1
#endif

int main(void)
{
    m_init_world();
    g.advise_only = nondet_int() != 0;
    m_havoc_tables();
    /* stall ring: any count (also negative or > OTD_STALLS); two entries arbitrary */
    g.nstall = nondet_int();
    g.stall_end_ns[0] = nondet_u64(); g.stall_len_ns[0] = nondet_u64();
    g.stall_end_ns[OTD_STALLS - 1] = nondet_u64(); g.stall_len_ns[OTD_STALLS - 1] = nondet_u64();
    m_sched_always_ok = 0;

    for (int k = 0; k < K; k++) {
        int c = nondet_int();
        if (c == 0) {
            m_actuate(m_new_verdict());
        } else if (c == 1) {
            m_undo_all();
        } else if (c == 2) {
            pthread_mutex_lock(&act_lock);          /* as undo_main does */
            check_follow_ups(ot_now_ns());
            pthread_mutex_unlock(&act_lock);
        } else {
            escalate(nondet_int(), "why");
        }
        __CPROVER_assert(m_one_action_per_thread(), "P3: at most one action held per thread");
        __CPROVER_assert(!act_lock.locked && !g.lock.locked, "P3: locks released after each call");
    }
    return 0;
}
