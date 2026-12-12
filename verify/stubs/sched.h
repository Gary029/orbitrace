/* verify stub: QNX 8.0 <sched.h> subset. Policy values as in QNX (FIFO 1, RR 2,
 * OTHER 3, SPORADIC 4). The sporadic fields are plain members here; on QNX they are
 * macros into a union, which does not matter for these proofs. */
#ifndef VSTUB_SCHED_H
#define VSTUB_SCHED_H
#include "time.h"
#define SCHED_FIFO     1
#define SCHED_RR       2
#define SCHED_OTHER    3
#define SCHED_SPORADIC 4
struct sched_param {
    int sched_priority;
    int sched_curpriority;
    int sched_ss_low_priority;
    int sched_ss_max_repl;
    struct timespec sched_ss_repl_period;
    struct timespec sched_ss_init_budget;
};
#endif
