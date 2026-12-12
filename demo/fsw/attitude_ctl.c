/*
 * attitude_ctl - the critical 100 Hz control loop.
 * Each job: read telemetry from bus_server, compute the control law, write the command
 * back, and kick the hardware watchdog. Released by a periodic timer pulse.
 * The control law's cost depends on the mission mode: coarse sun pointing in safe mode
 * (1.0 ms), nominal (1.5 ms), antenna tracking in downlink (1.8 ms), fine pointing with
 * jitter compensation while imaging (2.4 ms).
 */
#include "fsw.h"
#include "orbitrace.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <time.h>
#include <unistd.h>

#define PERIOD_NS   10000000ull
#define DEADLINE_NS 10000000ull
#define WORK_NS      1500000ull
#define PULSE_TICK  (_PULSE_CODE_MINAVAIL + 1)

static const uint64_t work_by_mode[MODE_COUNT] = { 1000000ull, 1500000ull, 2400000ull, 1800000ull };

static int bus_connect(void)
{
    for (;;) {
        int coid = name_open(FSW_BUS_NAME, 0);
        if (coid != -1) return coid;
        usleep(20000);
    }
}

int main(void)
{
    if (fsw_task_setup("attitude_ctl", 50, SCHED_FIFO) == -1) return 1;
    fsw_ctl_t *c = fsw_map(0);
    if (!c) { perror("fsw_map"); return 1; }
    int h = ot_task_register("attitude_ctl", PERIOD_NS, DEADLINE_NS, 1);
    ot_wdt_define(h, FSW_WDT_TIMEOUT_NS);

    int chid = ChannelCreate(_NTO_CHF_PRIVATE);
    int self = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    struct sigevent ev;
    /* The pulse carries priority 50: on QNX the receiving thread runs at the priority
     * of the pulse/message it receives (message-driven priority). */
    SIGEV_PULSE_INIT(&ev, self, 50, PULSE_TICK, 0);
    timer_t tm;
    timer_create(CLOCK_MONOTONIC, &ev, &tm);
    struct itimerspec its = { { 0, (long)PERIOD_NS }, { 0, (long)PERIOD_NS } };
    timer_settime(tm, 0, &its, NULL);

    int coid = bus_connect();
    uint64_t t0 = 0, k = 0, drift_since = 0;
    printf("attitude_ctl: running, period 10 ms\n");

    for (;;) {
        struct _pulse p;
        if (MsgReceivePulse(chid, &p, sizeof(p), NULL) == -1) continue;
        /* Ideal release: the schedule is anchored to the first timer pulse. A job that
         * starts late keeps its ideal release, so the delay counts as lateness; the
         * schedule realigns after the job (below). A pulse a little early counts from now. */
        uint64_t now = ot_now_ns();
        if (!t0) t0 = now;
        uint64_t release = t0 + k * PERIOD_NS;
        if (release > now) release = now;
        k++;

        ot_job_begin(h, release);

        bus_msg_t m;
        bus_reply_t r;
        memset(&m, 0, sizeof(m));
        m.type = BUS_GET;
        if (MsgSend(coid, &m, sizeof(m), &r, sizeof(r)) == -1) {
            ConnectDetach(coid);           /* server restarted: reconnect */
            coid = bus_connect();
        }

        /* Control law: work set by the mission mode, growing under the drift fault. */
        int mode = c->mode;
        uint64_t base = work_by_mode[mode >= 0 && mode < MODE_COUNT ? mode : MODE_NOMINAL];
        uint64_t work = base;
        if (fsw_fault_active(c, FAULT_DRIFT)) {
            if (!drift_since) drift_since = now;
            double secs = (double)(now - drift_since) / 1e9;
            work = (uint64_t)((double)base * (1.0 + secs)); /* +100% per second */
            if (work > 9 * WORK_NS) work = 9 * WORK_NS;
        } else {
            drift_since = 0;
        }
        ot_spin_cpu_ns(fsw_work(c, work));

        m.type = BUS_PUT_CMD;
        m.v[0] = -0.8 * r.v[0];
        m.v[1] = -0.8 * r.v[1];
        m.v[2] = -0.8 * r.v[2];
        if (MsgSend(coid, &m, sizeof(m), &r, sizeof(r)) == -1) {
            ConnectDetach(coid);
            coid = bus_connect();
        }
        ot_job_end(h);
        c->wdt_kick_ns = ot_now_ns();      /* kick the (simulated) hardware watchdog */

        /* Fell a period or more behind: the skipped releases were missed; realign. */
        uint64_t end = ot_now_ns();
        if (t0 + k * PERIOD_NS <= end) k = (end - t0) / PERIOD_NS + 1;
    }
}
