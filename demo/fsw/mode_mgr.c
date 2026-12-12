/*
 * mode_mgr - mission mode manager. Runs a compressed mission timeline (a real orbit would
 * hold each mode for minutes): nominal 30 s, imaging 12 s, nominal 20 s, downlink 12 s.
 *
 * It also owns the decision to enter safe mode. orbitraced may ASK for safe mode (through
 * liborbitrace) when its own containment did not stop the deadline misses, or when the
 * watchdog is about to expire; like a cFS Health & Safety request, the mode manager is
 * the one that commands it. Safe mode pauses the payload, drops to coarse sun pointing,
 * and holds for 15 s before the timeline resumes (on orbit, the ground would decide).
 *
 * It also runs the on-board orbit clock: eclipse entry and exit (power saving, see fsw.h),
 * published to orbitraced as the power state, and the orbit epoch its ground passes follow.
 */
#include "fsw.h"
#include "orbitrace.h"

#include <stdio.h>
#include <time.h>

typedef struct { int mode; int secs; } step_t;
static const step_t timeline[] = {
    { MODE_NOMINAL, 30 }, { MODE_IMAGING, 12 }, { MODE_NOMINAL, 20 }, { MODE_DOWNLINK, 12 },
};
#define NSTEPS (int)(sizeof(timeline) / sizeof(timeline[0]))
#define SAFE_HOLD_NS 15000000000ull

static void enter(fsw_ctl_t *c, int mode, const char *why)
{
    c->mode = mode;
    ot_mode_set(mode);
    printf("mode_mgr: -> %s%s%s\n", fsw_mode_names[mode], why ? ": " : "", why ? why : "");
    fflush(stdout);
}

int main(void)
{
    if (fsw_task_setup("mode_mgr", 40, SCHED_FIFO) == -1) return 1;
    fsw_ctl_t *c = fsw_map(0);
    if (!c) { perror("fsw_map"); return 1; }
    for (int m = 0; m < MODE_COUNT; m++) ot_mode_define(m, fsw_mode_names[m], m == MODE_SAFE);

    uint64_t epoch = ot_now_ns() + FSW_FIRST_PASS_NS;
    ot_orbit_define(epoch, FSW_ORBIT_NS);
    int ecl = -1;
    int step = 0;
    uint64_t step_end = ot_now_ns() + timeline[0].secs * 1000000000ull, safe_until = 0;
    enter(c, timeline[0].mode, "timeline");
    char why[96];
    for (;;) {
        struct timespec d = { 0, 20000000L };          /* 50 Hz */
        nanosleep(&d, NULL);
        uint64_t now = ot_now_ns();
        /* orbit phase in seconds from the pass centre, in [-T/2, T/2) */
        double T = FSW_ORBIT_NS / 1e9, ph = ((double)now - (double)epoch) / 1e9;
        ph -= T * (double)(long long)(ph / T);
        if (ph < -T / 2) ph += T;
        if (ph >= T / 2) ph -= T;
        int in_ecl = ph >= FSW_ECL_START_S && ph < FSW_ECL_END_S;
        if (in_ecl != ecl) {
            ecl = in_ecl;
            c->eclipse = in_ecl;
            ot_power_set(in_ecl);
            printf("mode_mgr: %s\n", in_ecl ? "eclipse entry: on battery, payload off, CPU at 80%"
                                            : "eclipse exit: sunlight, full power");
            fflush(stdout);
        }
        if (ot_mode_request(why, sizeof(why))) {
            if (c->mode != MODE_SAFE) enter(c, MODE_SAFE, why);
            safe_until = now + SAFE_HOLD_NS;
            continue;
        }
        if (safe_until) {
            if (now < safe_until) continue;
            safe_until = 0;
            step = 0;
            step_end = now + timeline[0].secs * 1000000000ull;
            enter(c, timeline[0].mode, "safe hold over, timeline resumes");
            continue;
        }
        if (now >= step_end) {
            step = (step + 1) % NSTEPS;
            step_end = now + timeline[step].secs * 1000000000ull;
            enter(c, timeline[step].mode, "timeline");
        }
    }
}
