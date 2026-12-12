/*
 * hk_logger - low-priority housekeeping: once a second, takes the store lock,
 * formats a log record (~2 ms CPU) and releases it.
 * Fault "inversion": once per injection it holds the lock for 20 ms of CPU work and
 * raises logger_holding, which makes the AI worker (prio 30) run flat out. The logger
 * (prio 10) is then starved while holding the lock: the Pathfinder pattern.
 */
#include "fsw.h"
#include "orbitrace.h"

#include <stdio.h>
#include <time.h>
#include <unistd.h>

int main(void)
{
    if (fsw_task_setup("hk_logger", 10, SCHED_RR) == -1) return 1;
    fsw_ctl_t *c = fsw_map(0);
    if (!c) { perror("fsw_map"); return 1; }
    int lock = ot_lock_register(FSW_LOCK_NAME);
    /* the 1 Hz rate group: monitored, not critical (a late housekeeping record is tolerable) */
    int h = ot_task_register("hk_logger", 1000000000ull, 1000000000ull, 0);
    printf("hk_logger: running\n");

    uint32_t seq_seen = c->fault_seq;
    uint64_t next = ot_now_ns() + 1000000000ull;
    for (;;) {
        if (fsw_fault_active(c, FAULT_INVERSION) && seq_seen != c->fault_seq) {
            seq_seen = c->fault_seq;
            ot_mutex_lock(lock, &c->store_lock);
            c->logger_holding = 1;
            ot_spin_cpu_ns(20000000ull);
            c->logger_holding = 0;
            ot_mutex_unlock(lock, &c->store_lock);
            continue;
        }
        uint64_t now = ot_now_ns();
        if (now >= next) {
            ot_job_begin(h, next);
            ot_mutex_lock(lock, &c->store_lock);
            ot_spin_cpu_ns(fsw_work(c, 2000000ull));
            ot_mutex_unlock(lock, &c->store_lock);
            ot_job_end(h);
            next += 1000000000ull;
            if (next <= now) next = now + 1000000000ull;   /* fell behind: skip, do not burst */
        }
        struct timespec ts = { 0, 50000000L };
        nanosleep(&ts, NULL);
    }
}
