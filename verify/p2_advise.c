/*
 * P2 - advise-only mode changes nothing on the system.
 * With g.advise_only = 1, K nondeterministic calls of actuate() (any verdict) and
 * escalate() (any mode state, any time) make no SchedSet, no kill and do not bump the
 * safe-mode request counter.
 */
#include "model.c"

#ifndef K
#define K 4
#endif

int main(void)
{
    m_init_world();
    m_havoc_tables();          /* any held actions and timestamps */
    g.advise_only = 1;
    uint32_t seq0 = m_shm.mode.request_seq;
    for (int k = 0; k < K; k++) {
        if (nondet_int()) {
            m_actuate(m_new_verdict());
        } else {
            m_shm.mode.mode = nondet_unsigned();
            __CPROVER_assume(m_shm.mode.mode < OT_MAX_MODES);
            escalate(nondet_int(), "why");
        }
    }
    __CPROVER_assert(m_nschedset == 0, "P2: no SchedSet in advise-only mode");
    __CPROVER_assert(m_nkill == 0, "P2: no kill in advise-only mode");
    __CPROVER_assert(m_shm.mode.request_seq == seq0, "P2: no safe-mode request in advise-only mode");
    return 0;
}
