/*
 * P5 - at most one safe-mode request per ESCALATE_GAP.
 * K calls of escalate() at nondeterministic, non-decreasing times, with the mode state
 * and advise-only flag changing nondeterministically between calls. A "request" is a
 * bump of shm->mode.request_seq. Any two requests must be >= ESCALATE_GAP apart.
 * Variant -DM_CLOCK_POSITIVE assumes the clock never reads 0.
 */
#include "model.c"

#ifndef K
#define K 4
#endif

int main(void)
{
    m_init_world();
    uint64_t req_t[K];
    int nreq = 0;
#ifdef M_CLOCK_POSITIVE
    __CPROVER_assume(m_now > 0);
#endif
    for (int k = 0; k < K; k++) {
        g.advise_only = nondet_int() != 0;
        m_shm.mode.mode = nondet_unsigned();
        __CPROVER_assume(m_shm.mode.mode < OT_MAX_MODES);
        m_shm.mode.names[m_shm.mode.safe_mode][0] = nondet_char();
        uint32_t s0 = m_shm.mode.request_seq;
        escalate(nondet_int(), "why");
        uint32_t d = m_shm.mode.request_seq - s0;
        __CPROVER_assert(d <= 1, "P5: at most one request per escalate() call");
        if (d) req_t[nreq++] = m_last_now;
    }
    for (int i = 0; i < nreq; i++)
        for (int j = i + 1; j < nreq; j++)
            __CPROVER_assert(req_t[j] - req_t[i] >= ESCALATE_GAP, "P5: safe-mode requests at least ESCALATE_GAP apart");
    return 0;
}
