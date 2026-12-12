/*
 * P6 - a response the ground disabled (PUS ST[19] event-action definition) is not taken.
 * From arbitrary tables and an arbitrary event-action table, one actuate() of any verdict:
 * if the ground disabled the response to that verdict's cause, actuate() makes no SchedSet
 * and no kill. With K = 1 from an arbitrary table this covers every call of any sequence.
 */
#include "model.c"

int main(void)
{
    m_init_world();
    m_havoc_tables();
    g.advise_only = 0;
    verdict_t *v = m_new_verdict();
    int disabled = v->cause > 0 && v->cause < CAUSE_COUNT && !g_ea_enabled[v->cause];
    int before = m_nschedset + m_nkill;
    m_actuate(v);
    if (disabled)
        __CPROVER_assert(m_nschedset + m_nkill == before,
                         "P6: no SchedSet or kill for a cause whose event-action the ground disabled");
    return 0;
}
